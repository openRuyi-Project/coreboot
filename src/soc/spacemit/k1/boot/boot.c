// SPDX-License-Identifier: GPL-2.0-only
/* SpacemiT K1 SRAM loader for SD, eMMC boot partition 1 and SPI NOR. */

#include <stdint.h>
#include <stddef.h>
#include <soc/boot_settings.h>

#define BIT(n)			(1U << (n))
#define REG32(addr)		(*(volatile uint32_t *)(uintptr_t)(addr))
#define UART0			0xd4017000U
#define APBC			0xd4015000U
#define MPMU			0xd4050000U
#define APBS			0xd4090000U
#define ACLK_CONTROL		0xd4282b88U
#define ACLK_CHANGE		BIT(4)
#define APB_CONTROL		(MPMU + 0x1050)
#define GENERIC_COUNTER		0xd5001000U
#define AIB_CLOCK		(APBC + 0x3c)
#define TWSI8_CLOCK		(APBC + 0x20)
#define UART_CLOCK		(APBC + 0x00)
#define UART_DDN		(MPMU + 0x14)
#define CLOCK_GATES		(MPMU + 0x1024)
#define PLL1_GATES		(APBS + 0x104)
#define UART_DATA		(UART0 + 0x00)
#define UART_IER		(UART0 + 0x04)
#define UART_FCR		(UART0 + 0x08)
#define UART_LCR		(UART0 + 0x0c)
#define UART_LSR		(UART0 + 0x14)
#define ROM_BASE		0x20000000UL
#define ROM_SIZE		0x400000U
#define BOOTBLOCK_OFFSET	0x60000U
#define BLOCK_SIZE		512U
#define TICKS_US		24

void k1_boot(void);
void k1_trap(unsigned long cause, unsigned long pc, unsigned long value);
void k1_putc(int ch);
void k1_hex(unsigned long value);
void k1_udelay(unsigned int us);
int k1_cpu_init(void);
int k1_dram_init(void);
int k1_mmc_read(int emmc, unsigned int lba, void *dst, unsigned int blocks);
int k1_spi_init(void);
int k1_spi_read(unsigned int offset, void *dst, unsigned int bytes);

static const volatile struct {
	char magic[8];
	uint32_t media;
	uint32_t crc;
} image = { { 'K', '1', 'R', 'U', 'Y', 'I', '0', '1' },
		   0x12345678, 0x5a5a5a5a };

void *memcpy(void *dest, const void *src, size_t len)
{
	uint8_t *out = dest;
	const uint8_t *in = src;

	while (len--)
		*out++ = *in++;
	return dest;
}

void *memset(void *dest, int value, size_t len)
{
	uint8_t *out = dest;

	while (len--)
		*out++ = value;
	return dest;
}

static unsigned long ticks(void)
{
	unsigned long now;

	__asm__ volatile ("rdtime %0" : "=r"(now));
	return now;
}

void k1_udelay(unsigned int us)
{
	unsigned long start = ticks();

	while (ticks() - start < (unsigned long)us * TICKS_US)
		;
}

static int bus_init(void)
{
	/* Use PLL1 / 8 for the PMU bus and PLL1 / 24 for the APB bus. */
	REG32(PLL1_GATES) |= BIT(7);
	REG32(CLOCK_GATES) |= BIT(13) | BIT(12);
	REG32(APB_CONTROL) |= 3;
	if ((REG32(ACLK_CONTROL) & 7) != 1) {
		REG32(ACLK_CONTROL) = (REG32(ACLK_CONTROL) & ~7U) | BIT(0);
		REG32(ACLK_CONTROL) |= ACLK_CHANGE;
	}
	for (unsigned int i = 0; i < 10000; i++) {
		if ((REG32(ACLK_CONTROL) & (ACLK_CHANGE | 7)) == 1)
			return 0;
		k1_udelay(1);
	}
	return -1;
}

static void p1_bus_init(void)
{
	/* P1 serves both the SD regulator and the SBI reset handler. */
	REG32(PLL1_GATES) |= BIT(3);
	REG32(CLOCK_GATES) |= BIT(6);
	REG32(TWSI8_CLOCK) = BIT(2);
	REG32(TWSI8_CLOCK) = BIT(2) | BIT(1) | BIT(0);
	REG32(TWSI8_CLOCK) = BIT(1) | BIT(0);
}

static void uart_init(void)
{
	REG32(AIB_CLOCK) = 3;
	/* GPIO 68 and 69 select UART0 TX and RX. */
	REG32(0xd401e114) = 0xd042;
	REG32(0xd401e118) = 0xd042;
	REG32(PLL1_GATES) |= BIT(7);
	REG32(CLOCK_GATES) |= BIT(1);
	/* PLL1 / 16 * 24 / (2 * 125) = 14.7456 MHz. */
	REG32(UART_DDN) = (125U << 16) | 24;
	REG32(UART_CLOCK) = BIT(4) | 3;
	REG32(UART_IER) = BIT(6);
	REG32(UART_LCR) = 0x83;
	REG32(UART_DATA) = 8;
	REG32(UART_IER) = 0;
	REG32(UART_LCR) = 3;
	REG32(UART_IER) = BIT(6);
	REG32(UART_FCR) = 7;
}

void k1_putc(int ch)
{
	for (unsigned int i = 0; i < 100000; i++) {
		if (REG32(UART_LSR) & BIT(5)) {
			REG32(UART_DATA) = ch;
			break;
		}
	}
}

static void print(const char *str)
{
	while (*str) {
		if (*str == '\n')
			k1_putc('\r');
		k1_putc(*str++);
	}
}

void k1_hex(unsigned long value)
{
	if (value > 15)
		k1_hex(value >> 4);
	k1_putc("0123456789abcdef"[value & 15]);
}

void k1_trap(unsigned long cause, unsigned long pc, unsigned long value)
{
	print("K1 trap ");
	k1_hex(cause);
	k1_putc(' ');
	k1_hex(pc);
	k1_putc(' ');
	k1_hex(value);
	print("\n");
}

static uint32_t crc32(const uint8_t *data, size_t len)
{
	uint32_t crc = UINT32_MAX;

	while (len--) {
		crc ^= *data++;
		for (int i = 0; i < 8; i++)
			crc = (crc >> 1) ^ (0xedb88320U & -(crc & 1));
	}
	return ~crc;
}

static int load_image(enum k1_boot_media media)
{
	const unsigned int start = media == K1_BOOT_EMMC ? K1_SETTINGS_OFFSET : BOOTBLOCK_OFFSET;
	void *slots = (void *)(ROM_BASE + K1_SETTINGS_OFFSET + K1_SETTINGS_STRIDE);
	void *dst = (void *)(ROM_BASE + start);

	if (media != K1_BOOT_SPI)
		return k1_mmc_read(media == K1_BOOT_EMMC, start / BLOCK_SIZE, dst,
				   (ROM_SIZE - start) / BLOCK_SIZE);

	/*
	 * The two SPI erase sectors follow the ROM so an update preserves them.
	 * Copy them to the same DRAM slots used for eMMC boot0.
	 */
	if (k1_spi_init() || k1_spi_read(start, dst, ROM_SIZE - start))
		return -1;
	return k1_spi_read(ROM_SIZE, slots, 2 * K1_SETTINGS_STRIDE);
}

static int valid(const struct settings_record *r)
{
	return r->magic == K1_RECORD_MAGIC &&
	       !(r->defaults & ~K1_DEFAULTS_MASK) && r->mode <= K1_MODE_REPORT &&
	       r->crc == crc32((const uint8_t *)r, offsetof(struct settings_record, crc));
}

static void select_settings(enum k1_boot_media media)
{
	const uintptr_t base = ROM_BASE + K1_SETTINGS_OFFSET;
	struct k1_boot_settings *boot = (void *)base;
	const struct settings_record *a = (void *)(base + K1_SETTINGS_STRIDE);
	const struct settings_record *b = (void *)(base + 2 * K1_SETTINGS_STRIDE);

	boot->media = media;
	boot->mode = K1_MODE_EMULATE;
	if (media == K1_BOOT_SPI)
		boot->magic = K1_SETTINGS_MAGIC;
	if (media == K1_BOOT_SD || boot->magic != K1_SETTINGS_MAGIC) {
		boot->magic = 0;
		return;
	}

	/* Update only the DRAM copy of the marker sector. */
	if (valid(b) && (!valid(a) || (int32_t)(b->generation - a->generation) > 0))
		a = b;
	boot->defaults = UINT32_MAX;
	if (valid(a)) {
		boot->defaults = a->defaults;
		boot->mode = a->mode;
	}
}

void k1_boot(void)
{
	const enum k1_boot_media media = image.media;
	uint8_t *entry = (uint8_t *)(ROM_BASE + BOOTBLOCK_OFFSET);
	const unsigned int length = ROM_SIZE - BOOTBLOCK_OFFSET;

	REG32(GENERIC_COUNTER) |= BIT(0);
	uart_init();
	print("K1 SRAM: ");
	if (media == K1_BOOT_SD)
		print("SD\n");
	else if (media == K1_BOOT_EMMC)
		print("eMMC boot0\n");
	else if (media == K1_BOOT_SPI)
		print("SPI NOR\n");
	else {
		print("invalid boot medium\n");
		return;
	}
	/* Retain the K1 boot clock tree through LPDDR4X training. */
	REG32(CLOCK_GATES) |= 0x2dffff;
	if (bus_init()) {
		print("K1: bus clock setup failed\n");
		return;
	}
	p1_bus_init();
	if (k1_cpu_init())
		print("K1: CPU clock setup failed\n");
	if (k1_dram_init()) {
		print("K1: DDR initialization failed\n");
		return;
	}
	print("K1: DDR ready\n");
	for (unsigned int attempt = 0; attempt < 3; attempt++) {
		if (load_image(media)) {
			print("K1: media read failed\n");
			continue;
		}
		if (crc32(entry, length) == image.crc)
			goto start;
		print("K1: firmware CRC mismatch\n");
	}
	return;

start:
	select_settings(media);
	print("K1: starting coreboot\n");
	__asm__ volatile ("fence iorw, iorw\nfence.i" ::: "memory");
	((void (*)(unsigned long, unsigned long))entry)(0, 0);
}
