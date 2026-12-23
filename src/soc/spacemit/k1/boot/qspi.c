// SPDX-License-Identifier: GPL-2.0-only
/*
 * K1 QSPI AHB read setup adapted from SpacemiT U-Boot
 * 7373eca5113a25b1b301f03b11f10839d80116bb, drivers/spi/k1x_qspi.c.
 * Copyright (c) 2023, spacemit Corporation.
 */

#include <stdint.h>

void k1_udelay(unsigned int us);
int k1_spi_init(void);
int k1_spi_read(unsigned int offset, void *dst, unsigned int bytes);

#define BIT(n)			(1U << (n))
#define PLL1_GATES		0xd4090104UL
#define PLL1_DIV23		BIT(20)
#define QSPI_CLOCK		0xd4282860UL
#define RESET_RELEASE		(BIT(0) | BIT(1))
#define CLOCK_ENABLE		(BIT(3) | BIT(4))
#define CLOCK_MUX		(7U << 6)
#define CLOCK_PLL1_DIV23	(5U << 6)
#define CLOCK_DIV		(7U << 9)
#define CLOCK_DIV5		(4U << 9)
#define CLOCK_CHANGE		BIT(12)

#define WINDOW			0xb8000000UL
#define WINDOW_BYTES		BIT(24)
#define QSPI(reg)		(0xd420c000UL + (reg))
#define MCR			QSPI(0x000)
#define MCR_RESET		(BIT(0) | BIT(1))
#define MCR_ENDIAN		(3U << 2)
#define MCR_DISABLE		BIT(14)
#define MCR_IDLE_DATA		(15U << 16)
#define BUFCR(n)		QSPI(0x010 + 4 * (n))
#define BUF_UNUSED		0xe
#define BUF_ALL_MASTERS		BIT(31)
#define BUF_512_BYTES		((512U / 8) << 8)
#define BFGENCR			QSPI(0x020)
#define SOCCR			QSPI(0x024)
#define BUFIND(n)		QSPI(0x030 + 4 * (n))
#define SFAR			QSPI(0x100)
#define SFACR			QSPI(0x104)
#define SMPR			QSPI(0x108)
#define SR			QSPI(0x15c)
#define SR_ACTIVE		(BIT(0) | BIT(1) | BIT(2))
#define FR			QSPI(0x160)
#define FR_XIP			BIT(1)
#define FR_IP_REJECT		BIT(6)
#define RSER			QSPI(0x164)
#define SPTRCLR			QSPI(0x16c)
#define SPTRCLR_AHB		BIT(0)
#define FLASH_TOP(n)		QSPI(0x180 + 4 * (n))
#define LUTKEY			QSPI(0x300)
#define LUT_KEY			0x5af05af0
#define LCKCR			QSPI(0x304)
#define LUT_LOCK		BIT(0)
#define LUT_UNLOCK		BIT(1)
#define LUT(n)			QSPI(0x310 + 4 * (n))
#define LUT_CMD			(1U << 10)
#define LUT_ADDR		(2U << 10)
#define LUT_READ		(7U << 10)
#define NOR_READ		0x03

static uint32_t read_reg(uintptr_t addr)
{
	uint32_t value = *(volatile uint32_t *)addr;

	__asm__ volatile ("fence iorw, iorw" ::: "memory");
	return value;
}

static void write_reg(uintptr_t addr, uint32_t value)
{
	*(volatile uint32_t *)addr = value;
	__asm__ volatile ("fence iorw, iorw" ::: "memory");
}

static int wait_clear(uintptr_t addr, uint32_t mask)
{
	for (unsigned int i = 0; i < 10000; i++) {
		if (!(read_reg(addr) & mask))
			return 0;
		k1_udelay(1);
	}
	return -1;
}

static int prepare_clock(void)
{
	/* Keep the BootROM pads. PLL1 / 23 / 5 supplies 21.37 MHz. */
	const uint32_t rate = CLOCK_PLL1_DIV23 | CLOCK_DIV5;
	uint32_t value = read_reg(QSPI_CLOCK) & ~(CLOCK_ENABLE | CLOCK_CHANGE);

	write_reg(PLL1_GATES, read_reg(PLL1_GATES) | PLL1_DIV23);
	if (!(read_reg(PLL1_GATES) & PLL1_DIV23))
		return -1;
	write_reg(QSPI_CLOCK, value);
	value = (value & ~(CLOCK_MUX | CLOCK_DIV)) | rate;
	write_reg(QSPI_CLOCK, value);
	write_reg(QSPI_CLOCK, value | CLOCK_CHANGE);
	if (wait_clear(QSPI_CLOCK, CLOCK_CHANGE))
		return -1;
	value |= CLOCK_ENABLE;
	write_reg(QSPI_CLOCK, value);
	write_reg(QSPI_CLOCK, value & ~RESET_RELEASE);
	k1_udelay(1);
	write_reg(QSPI_CLOCK, value | RESET_RELEASE);
	return (read_reg(QSPI_CLOCK) & (CLOCK_MUX | CLOCK_DIV | CLOCK_ENABLE | RESET_RELEASE))
		== (rate | CLOCK_ENABLE | RESET_RELEASE) ? 0 : -1;
}

int k1_spi_init(void)
{
	const uint32_t command = LUT_CMD | NOR_READ | ((LUT_ADDR | 24) << 16);
	uint32_t value;

	if (prepare_clock() || wait_clear(SR, SR_ACTIVE) || (read_reg(FR) & FR_XIP))
		return -1;
	value = read_reg(MCR) & ~MCR_RESET;
	write_reg(MCR, value | MCR_RESET);
	/* Hold reset for at least one AHB clock and two serial clocks. */
	k1_udelay(1);
	write_reg(MCR, value);
	write_reg(MCR, value | MCR_DISABLE);
	write_reg(SMPR, 0); /* Sample below 104 MHz. */
	write_reg(SOCCR, 8); /* K1 controller timing from the reference driver. */
	write_reg(SFAR, WINDOW);
	if (read_reg(FR) & FR_IP_REJECT)
		return -1;
	write_reg(SFACR, 0);

	/* Assign the entire AHB buffer to buffer 3 and decode only CS0. */
	for (unsigned int i = 0; i < 3; i++) {
		write_reg(BUFIND(i), 0);
		write_reg(BUFCR(i), BUF_UNUSED);
	}
	write_reg(BUFCR(3), BUF_ALL_MASTERS | BUF_512_BYTES);
	for (unsigned int i = 0; i < 4; i++)
		write_reg(FLASH_TOP(i), WINDOW + WINDOW_BYTES);
	write_reg(BFGENCR, 0);
	write_reg(MCR, (value & ~MCR_DISABLE) | MCR_ENDIAN | MCR_IDLE_DATA);
	write_reg(RSER, 0);
	write_reg(SPTRCLR, SPTRCLR_AHB);
	write_reg(FR, UINT32_MAX);

	/* AHB sequence 0: single-lane READ, 24-bit address, data, STOP. */
	write_reg(LUTKEY, LUT_KEY);
	write_reg(LCKCR, LUT_UNLOCK);
	write_reg(LUT(0), command);
	write_reg(LUT(1), LUT_READ);
	write_reg(LUT(2), 0);
	write_reg(LUT(3), 0);
	write_reg(LUTKEY, LUT_KEY);
	write_reg(LCKCR, LUT_LOCK);
	return read_reg(LUT(0)) == command && read_reg(LUT(1)) == LUT_READ ? 0 : -1;
}

int k1_spi_read(unsigned int offset, void *dst, unsigned int bytes)
{
	const volatile uint32_t *src = (const void *)(WINDOW + offset);
	uint32_t *out = dst;

	if (offset >= WINDOW_BYTES || bytes > WINDOW_BYTES - offset ||
	    ((offset | (uintptr_t)dst | bytes) & 3))
		return -1;
	for (unsigned int i = 0; i < bytes / sizeof(*src); i++)
		out[i] = src[i];
	__asm__ volatile ("fence iorw, iorw" ::: "memory");
	return wait_clear(SR, SR_ACTIVE);
}
