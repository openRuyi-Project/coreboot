// SPDX-License-Identifier: GPL-2.0-only
/*
 * Read the next image from the medium selected by the K1 ROM.
 *
 * K1 register layout and PHY setup follow Linux sdhci-of-k1.c
 * (Copyright 2023-2025 SpacemiT and 2025 Yixun Lan). The command
 * spacing follows SpacemiT U-Boot's k1x_sdhci.c (Copyright 2025
 * Spacemit Inc.) and sdhci.c (Copyright 2011 Marvell Semiconductor).
 */

#include <stdint.h>

void k1_udelay(unsigned int us);
void k1_putc(int ch);
void k1_hex(unsigned long value);

int k1_mmc_read(int emmc, unsigned int lba, void *dst, unsigned int blocks);

#define BIT(n)			(1U << (n))
#define SD_BASE			0xd4280000UL
#define EMMC_BASE		0xd4281000UL
#define PLL1_GATES		0xd4090104UL
#define PLL1_DIV6		BIT(5)
#define MPMU_STATUS		0xd4050010UL
#define PLL1_LOCK		BIT(27)
#define MPMU_GATES		0xd4051024UL
#define PLL1_409M6		BIT(0)
#define APMU_SDH0		0xd4282854UL
#define APMU_SDH2		0xd42828e0UL
#define AXI_RUN			(BIT(3) | BIT(0))
#define SDH_RUN			(BIT(4) | BIT(1))
#define SDH_RATE_MASK		((7U << 5) | (7U << 8))
#define SDH_DIV2		BIT(8)
#define SDH_RATE_CHANGE		BIT(11)

#define APBC_AIB		0xd401503cUL
#define AIB_RUN			(BIT(0) | BIT(1))
#define AIB_RESET		BIT(2)
#define APBC_ASFAR		0xd4015050UL
#define APBC_ASSAR		0xd4015054UL
#define MFPR_MMC_DOMAIN		0xd401e81cUL
#define MFPR_SD(pin)		(0xd401e000UL + 4 * ((pin) + 6))
#define PAD_DRIVE_19MA		BIT(10)
#define PAD_PULL_UP		(BIT(15) | BIT(14) | BIT(3))
#define PAD_PULL_DOWN		(BIT(15) | BIT(13))

#define BLOCK_SIZE		0x04
#define BLOCK_COUNT		0x06
#define ARGUMENT		0x08
#define TRANSFER		0x0c
#define COUNT_ENABLE		BIT(1)
#define AUTO_CMD12		BIT(2)
#define READ_DATA		BIT(4)
#define MULTI_BLOCK		BIT(5)
#define COMMAND			0x0e
#define RESP_CRC		BIT(3)
#define RESP_INDEX		BIT(4)
#define CMD_DATA		BIT(5)
#define CMD_ABORT		(BIT(6) | BIT(7))
#define RESP_NONE		0
#define RESP_R2			(1 | RESP_CRC)
#define RESP_R3			2
#define RESP_R6_R7		(2 | RESP_CRC | RESP_INDEX)
#define CHECK_STATUS		BIT(8) /* software flag */
#define RESP_R1			(RESP_R6_R7 | CHECK_STATUS)
#define RESP_R1B		(3 | RESP_CRC | RESP_INDEX | CHECK_STATUS)
#define RESPONSE		0x10
#define FIFO			0x20
#define PRESENT			0x24
#define CMD_INHIBIT		BIT(0)
#define DATA_INHIBIT		BIT(1)
#define DATA_AVAILABLE		BIT(11)
#define HOST_CONTROL		0x28
#define CD_OVERRIDE_PRESENT	(BIT(7) | BIT(6))
#define POWER			0x29
#define POWER_3V3_ON		0xf
#define CLOCK			0x2c
#define CLOCK_INTERNAL		BIT(0)
#define CLOCK_STABLE		BIT(1)
#define CLOCK_CARD		BIT(2)
#define TIMEOUT			0x2e
#define RESET			0x2f
#define RESET_ALL		BIT(0)
#define RESET_LINES		(BIT(1) | BIT(2))
#define IRQ_STATUS		0x30
#define IRQ_ENABLE		0x34
#define SIGNAL_ENABLE		0x38
#define COMMAND_DONE		BIT(0)
#define TRANSFER_DONE		BIT(1)
#define READ_READY		BIT(5)
#define ERROR_IRQS		0x01ff8000U
#define HOST_CONTROL2		0x3e
#define SIGNAL_1V8		BIT(3)

#define K1_LEGACY		0x10c
#define PAD_CLOCK		BIT(6)
#define K1_MMC			0x114
#define MMC_CARD_MODE		BIT(12)
#define MMC_HS_MODES		(BIT(10) | BIT(9) | BIT(8))
#define K1_TX			0x11c
#define TX_DELAY_LINE		BIT(31)
#define TX_INTERNAL_CLOCK	BIT(30)
#define K1_PHY			0x160
#define PHY_FUNCTION		(BIT(0) | BIT(1))
#define K1_PHY_PADS		0x178
#define PHY_DRIVE_MASK		7
#define PHY_BIAS_DRIVE4		(BIT(5) | 4)

#define SECTOR_SIZE		512U
#define OCR_3V3			(BIT(20) | BIT(21))
#define OCR_SECTOR		BIT(30)
#define OCR_READY		BIT(31)
#define R1_ERRORS		0xfff9a080U /* includes SWITCH_ERROR */
#define R1_APP_CMD		BIT(5)
#define R1_READY		BIT(8)
#define R1_STATE_MASK		(15 << 9)
#define R1_TRANSFER		(4 << 9)
#define EMMC_RCA		BIT(16)
#define EXT_CSD_PART_CONFIG	179
#define EXT_CSD_BOOT_SIZE_MULT	226
#define PART_ACCESS_MASK	7
#define PART_BOOT1		1
#define SWITCH_WRITE_BYTE	(3 << 24)

#define REG8(addr)		(*(volatile uint8_t *)(addr))
#define REG16(addr)		(*(volatile uint16_t *)(addr))
#define REG32(addr)		(*(volatile uint32_t *)(addr))

static void barrier(void)
{
	__asm__ volatile("fence iorw, iorw" ::: "memory");
}

static int reset(uintptr_t base, unsigned int mask)
{
	REG8(base + RESET) = mask;
	for (unsigned int n = 0; n < 10000; n++) {
		if (!(REG8(base + RESET) & mask))
			return 0;
		k1_udelay(10);
	}
	return -1;
}

/* SDHCI 3.0 encodes half the requested divisor in two fields. */
static int set_clock(uintptr_t base, unsigned int divisor)
{
	unsigned int div = divisor / 2;
	uint16_t clock = ((div & 0xff) << 8) | ((div & 0x300) >> 2) | CLOCK_INTERNAL;

	REG16(base + CLOCK) = 0;
	REG16(base + CLOCK) = clock;
	for (unsigned int n = 0; n < 2000; n++) {
		if (REG16(base + CLOCK) & CLOCK_STABLE) {
			REG16(base + CLOCK) = clock | CLOCK_CARD;
			/* Provide idle cycles at the new rate before issuing a command. */
			k1_udelay(1000);
			return 0;
		}
		k1_udelay(10);
	}
	return -1;
}

static int host_init(uintptr_t base)
{
	uintptr_t clk = base == SD_BASE ? APMU_SDH0 : APMU_SDH2;

	/* The preceding stage supplies PLL1 at 2457.6 MHz and the card rails. */
	if (!(REG32(MPMU_STATUS) & PLL1_LOCK))
		return -1;
	REG32(PLL1_GATES) |= PLL1_DIV6;
	REG32(MPMU_GATES) |= PLL1_409M6;
	REG32(APMU_SDH0) |= AXI_RUN; /* Shared by SDH0 and SDH2. */
	REG32(clk) |= SDH_RUN;
	barrier();
	REG16(base + CLOCK) = 0;
	if ((REG32(clk) & SDH_RATE_MASK) != SDH_DIV2) {
		/* Select parent 0, PLL1/6, then divide by two for 204.8 MHz. */
		REG32(clk) = (REG32(clk) & ~SDH_RATE_MASK) | SDH_DIV2;
		REG32(clk) |= SDH_RATE_CHANGE;
	}
	for (unsigned int n = 0; n < 2000 && (REG32(clk) & SDH_RATE_CHANGE); n++)
		k1_udelay(5);
	if ((REG32(clk) & (SDH_RATE_CHANGE | SDH_RATE_MASK | SDH_RUN)) !=
	    (SDH_DIV2 | SDH_RUN) || reset(base, RESET_ALL))
		return -1;

	/* Legacy one-bit mode requires neither voltage switching nor DLL tuning. */
	if (base == SD_BASE) {
		REG32(APBC_AIB) = (REG32(APBC_AIB) & ~AIB_RESET) | AIB_RUN;
		/* Unlock a single domain write. Clear V18EN for the 3.3 V socket. */
		REG32(APBC_ASFAR) = 0xbaba;
		REG32(APBC_ASSAR) = 0xeb10;
		REG32(MFPR_MMC_DOMAIN) = 0;
		for (unsigned int pin = 104; pin <= 108; pin++)
			REG32(MFPR_SD(pin)) = PAD_DRIVE_19MA | PAD_PULL_UP;
		REG32(MFPR_SD(109)) = PAD_DRIVE_19MA | PAD_PULL_DOWN;
	} else {
		REG32(base + K1_PHY) |= PHY_FUNCTION;
		REG32(base + K1_PHY_PADS) = (REG32(base + K1_PHY_PADS) &
					    ~PHY_DRIVE_MASK) | PHY_BIAS_DRIVE4;
		REG32(base + K1_MMC) = (REG32(base + K1_MMC) & ~MMC_HS_MODES) |
				       MMC_CARD_MODE;
		REG16(base + HOST_CONTROL2) = SIGNAL_1V8;
	}
	REG32(base + K1_TX) = (REG32(base + K1_TX) & ~TX_DELAY_LINE) | TX_INTERNAL_CLOCK;
	REG32(base + K1_LEGACY) |= PAD_CLOCK;
	REG8(base + HOST_CONTROL) = CD_OVERRIDE_PRESENT;
	REG8(base + POWER) = POWER_3V3_ON;
	REG8(base + TIMEOUT) = 0xe;
	REG32(base + SIGNAL_ENABLE) = 0;
	REG32(base + IRQ_ENABLE) = COMMAND_DONE | TRANSFER_DONE | READ_READY | ERROR_IRQS;
	if (set_clock(base, 1024)) /* 200 kHz */
		return -1;
	return 0;
}

static int wait_event(uintptr_t base, uint32_t mask)
{
	for (unsigned int n = 0; n < 100000; n++) {
		uint32_t status = REG32(base + IRQ_STATUS);
		if (status & ERROR_IRQS)
			return -1;
		if ((status & mask) == mask &&
		    (mask != READ_READY || (REG32(base + PRESENT) & DATA_AVAILABLE))) {
			REG32(base + IRQ_STATUS) = mask;
			return 0;
		}
		k1_udelay(10);
	}
	return -1;
}

static int command(uintptr_t base, unsigned int cmd, uint32_t arg, unsigned int flags)
{
	uint32_t inhibit = cmd == 12 ? CMD_INHIBIT : CMD_INHIBIT | DATA_INHIBIT;
	uint32_t done = COMMAND_DONE;
	if ((flags & 3) == 3)
		done |= TRANSFER_DONE;

	for (unsigned int n = 0; REG32(base + PRESENT) & inhibit; n++) {
		if (n == 10000)
			goto error;
		k1_udelay(10);
	}
	REG32(base + IRQ_STATUS) = UINT32_MAX;
	if (!(flags & CMD_DATA))
		REG16(base + TRANSFER) = 0;
	REG32(base + ARGUMENT) = arg;
	barrier();
	REG16(base + COMMAND) = (cmd << 8) | (flags & 0xff);
	if (wait_event(base, done))
		goto error;
	if ((flags & CHECK_STATUS) && (REG32(base + RESPONSE) & R1_ERRORS))
		goto error;

	if (!(flags & CMD_DATA))
		k1_udelay(1000); /* K1 SDHCI_QUIRK_WAIT_SEND_CMD */
	return 0;

error:
	k1_putc('C');
	k1_hex(cmd);
	k1_putc(':');
	k1_hex(REG32(base + IRQ_STATUS));
	k1_putc(':');
	k1_hex(REG32(base + RESPONSE));
	reset(base, RESET_LINES);
	return -1;
}

static int identify(uintptr_t base, int *sector_mode)
{
	uint32_t ocr = 0;
	uint32_t rca = EMMC_RCA;

	if (command(base, 0, 0, RESP_NONE))
		return -1;
	if (base == SD_BASE) {
		/* SEND_IF_COND before requesting a high-capacity SD card. */
		if (command(base, 8, 0x1aa, RESP_R6_R7) ||
		    (REG32(base + RESPONSE) & 0xfff) != 0x1aa)
			return -1;
	}

	for (unsigned int n = 0; n < 1000; n++) {
		if (base == SD_BASE) {
			if (command(base, 55, 0, RESP_R1) ||
			    !(REG32(base + RESPONSE) & R1_APP_CMD) ||
			    command(base, 41, OCR_SECTOR | OCR_3V3, RESP_R3))
				return -1;
		} else if (command(base, 1, OCR_SECTOR | OCR_3V3, RESP_R3)) {
			return -1;
		}
		ocr = REG32(base + RESPONSE);
		if (ocr & OCR_READY)
			break;
	}
	if (!(ocr & OCR_READY) || !(ocr & OCR_3V3))
		return -1;

	*sector_mode = !!(ocr & OCR_SECTOR);
	if (command(base, 2, 0, RESP_R2))
		return -1;
	if (base == SD_BASE) {
		if (command(base, 3, 0, RESP_R6_R7))
			return -1;
		rca = REG32(base + RESPONSE) & 0xffff0000U;
		if (!rca || (REG32(base + RESPONSE) & 0xe000))
			return -1;
	} else if (command(base, 3, rca, RESP_R1)) {
		return -1;
	}
	if (command(base, 7, rca, RESP_R1B))
		return -1;
	if (!*sector_mode && command(base, 16, SECTOR_SIZE, RESP_R1))
		return -1;

	return set_clock(base, 16); /* 12.8 MHz */
}

static int read_data(uintptr_t base, unsigned int cmd, uint32_t arg,
		     uint8_t *dst, unsigned int blocks)
{
	unsigned int mode = READ_DATA | COUNT_ENABLE;
	if (blocks > 1) {
		mode |= MULTI_BLOCK;
		/* SET_BLOCK_COUNT is optional on SD cards. */
		if (base == SD_BASE)
			mode |= AUTO_CMD12;
		else if (command(base, 23, blocks, RESP_R1))
			return -1;
	}

	REG16(base + BLOCK_SIZE) = SECTOR_SIZE;
	REG16(base + BLOCK_COUNT) = blocks;
	REG16(base + TRANSFER) = mode;
	if (command(base, cmd, arg, RESP_R1 | CMD_DATA))
		goto stop;

	for (unsigned int i = 0; i < blocks; i++) {
		if (wait_event(base, READ_READY))
			goto error;
		for (unsigned int j = 0; j < SECTOR_SIZE / 4; j++) {
			uint32_t word = REG32(base + FIFO);
			/* The FIFO requires word reads even for unaligned destinations. */
			*dst++ = word;
			*dst++ = word >> 8;
			*dst++ = word >> 16;
			*dst++ = word >> 24;
		}
	}
	if (wait_event(base, TRANSFER_DONE))
		goto error;
	k1_udelay(1000);
	return 0;

error:
	k1_putc('D');
	k1_hex(REG32(base + IRQ_STATUS));
	reset(base, RESET_LINES);
stop:
	if (blocks > 1)
		command(base, 12, 0, RESP_R1B | CMD_ABORT);
	return -1;
}

/* CMD6 writes just EXT_CSD[179]. The caller preserves BOOT_ACK and BOOT_ENABLE. */
static int switch_partition(uintptr_t base, uint8_t config)
{
	uint32_t arg = SWITCH_WRITE_BYTE | (EXT_CSD_PART_CONFIG << 16) | (config << 8);
	if (command(base, 6, arg, RESP_R1B))
		return -1;
	for (unsigned int n = 0; n < 300; n++) {
		if (command(base, 13, EMMC_RCA, RESP_R1))
			return -1;
		if ((REG32(base + RESPONSE) & (R1_READY | R1_STATE_MASK)) ==
		    (R1_READY | R1_TRANSFER))
			return 0;
	}
	return -1;
}

int k1_mmc_read(int emmc, unsigned int lba, void *dst, unsigned int blocks)
{
	uintptr_t base = emmc ? EMMC_BASE : SD_BASE;
	uint8_t *out = dst;
	uint8_t ext[SECTOR_SIZE];
	uint8_t config = 0;
	int restore = 0;
	int sector_mode;
	int ret = -1;

	if (!blocks || blocks - 1 > UINT32_MAX - lba ||
	    (uintptr_t)dst > UINTPTR_MAX - (uintptr_t)blocks * SECTOR_SIZE)
		return -1;
	if (host_init(base))
		return -1;
	if (identify(base, &sector_mode))
		goto done;
	if (!sector_mode && lba + blocks - 1 > UINT32_MAX / SECTOR_SIZE)
		goto done;

	if (emmc) {
		if (read_data(base, 8, 0, ext, 1))
			goto done;
		/* BOOT_SIZE_MULT is measured in 128 KiB units per partition. */
		unsigned int limit = ext[EXT_CSD_BOOT_SIZE_MULT] * 256U;
		if (lba >= limit || blocks > limit - lba)
			goto done;
		config = ext[EXT_CSD_PART_CONFIG];
		if ((config & PART_ACCESS_MASK) != PART_BOOT1) {
			restore = 1;
			if (switch_partition(base, (config & ~PART_ACCESS_MASK) | PART_BOOT1))
				goto done;
		}
	}

	while (blocks) {
		unsigned int count = blocks > UINT16_MAX ? UINT16_MAX : blocks;
		uint32_t arg = sector_mode ? lba : lba * SECTOR_SIZE;
		if (read_data(base, count == 1 ? 17 : 18, arg, out, count))
			goto done;
		blocks -= count;
		lba += count;
		out += count * SECTOR_SIZE;
	}
	ret = 0;

done:
	if (restore && switch_partition(base, config)) {
		k1_putc('R');
		ret = -1;
	}
	REG16(base + CLOCK) = 0;
	barrier();
	return ret;
}
