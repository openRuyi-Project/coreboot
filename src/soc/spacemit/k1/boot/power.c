// SPDX-License-Identifier: GPL-2.0-only
/*
 * K1 CPU operating point from the BPI-F3 device tree and SpacemiT's
 * k1-x SPL (Copyright 2023 Spacemit, Inc.). TWSI timing follows Linux
 * i2c-k1.c (Copyright 2024-2025 Troy Mitchell). PLL and cluster fields
 * follow Linux ccu-k1.c (Copyright 2024 SpacemiT Technology Co. Ltd
 * and 2024-2025 Haylen Chu).
 */

#include <stdint.h>

void k1_udelay(unsigned int us);
void k1_putc(int ch);
void k1_hex(unsigned long value);
int k1_cpu_init(void);

#define BIT(n)			(1U << (n))
#define PWR_SCL			0xd401e1d4U
#define PWR_SDA			0xd401e1d8U
#define PAD_MUX			7U
#define TWSI8			0xd401d800U
#define ICR			(TWSI8 + 0x00)
#define START			BIT(0)
#define STOP			BIT(1)
#define NACK			BIT(2)
#define TRANSFER		BIT(3)
#define UNIT_RESET		BIT(10)
#define SCL_ENABLE		BIT(13)
#define UNIT_ENABLE		BIT(14)
#define NO_GENERAL_CALL		BIT(21)
#define DETECT_STOP		BIT(26)
#define MASTER			(SCL_ENABLE | UNIT_ENABLE | NO_GENERAL_CALL | DETECT_STOP)
#define ISR			(TWSI8 + 0x04)
#define NO_ACK			BIT(14)
#define BUSY			(BIT(15) | BIT(16) | BIT(17))
#define TX_EMPTY		BIT(19)
#define RX_FULL			BIT(20)
#define ERRORS			(BIT(18) | BIT(22) | BIT(31))
#define STOP_DETECTED		BIT(26)
#define EVENTS			(TX_EMPTY | RX_FULL | ERRORS | STOP_DETECTED)
#define IDBR			(TWSI8 + 0x0c)
#define ILCR			(TWSI8 + 0x10)
#define STANDARD_LOAD_MASK	0x1ffU
#define STANDARD_LOAD		154
#define IWCR			(TWSI8 + 0x14)
#define WAIT_COUNTS		(10 | (1 << 5) | (5 << 10))
#define IRCR			(TWSI8 + 0x18)
#define BYPASS_SDA_GLITCH_FIX	BIT(7)
#define IBMR			(TWSI8 + 0x1c)
#define LINES_HIGH		(BIT(0) | BIT(1))

#define P1_ADDR			0x41
#define BUCK1_CONTROL		0x47
#define BUCK_ENABLE		BIT(0)
#define BUCK1_VSEL		0x48
#define BUCK1_1050MV		((1050000 - 500000) / 5000)

#define PLL3_CONFIG		0xd4090124U
#define PLL3_GATES		0xd4090128U
#define PLL3_CONTROL		0xd409012cU
#define PLL3_3200_CONFIG	0x0050dd67U
#define PLL3_3200_CONTROL	0x43eaaaabU
#define PLL_ENABLE		BIT(31)
#define PLL3_DIV2		BIT(1)
#define MPMU_STATUS		0xd4050010U
#define PLL3_LOCK		BIT(29)
#define CPU_CLOCK(n)		(0xd4282b8cU + 4 * (n))
#define CORE_SOURCE		7U
#define CORE_HIGH		7U
#define CHANGE_REQUEST		BIT(12)
#define HIGH_BYPASS_DIV2	BIT(13)

static uint32_t reg_read(uintptr_t addr)
{
	uint32_t value = *(volatile uint32_t *)addr;
	__asm__ volatile("fence iorw, iorw" ::: "memory");
	return value;
}

static void reg_write(uintptr_t addr, uint32_t value)
{
	*(volatile uint32_t *)addr = value;
	__asm__ volatile("fence iorw, iorw" ::: "memory");
}

static int report(uintptr_t reg, uint32_t value)
{
	k1_putc('P');
	k1_hex(reg);
	k1_putc(':');
	k1_hex(value);
	return -1;
}

static int wait_bits(uintptr_t reg, uint32_t mask, uint32_t expected, unsigned int usec)
{
	for (unsigned int i = 0; i < usec; i += 5) {
		if ((reg_read(reg) & mask) == expected)
			return 0;
		k1_udelay(5);
	}
	return report(reg, reg_read(reg));
}

/* The caller has already enabled the TWSI8 and pin controller clocks. */
static void p1_init(void)
{
	reg_write(PWR_SCL, reg_read(PWR_SCL) & ~PAD_MUX);
	reg_write(PWR_SDA, reg_read(PWR_SDA) & ~PAD_MUX);
	reg_write(ICR, 0);
	k1_udelay(10);
	reg_write(ICR, UNIT_RESET);
	k1_udelay(10);
	reg_write(ICR, MASTER & ~UNIT_ENABLE);
	/* The K1 SDA glitch fix delays repeated START. */
	reg_write(IRCR, reg_read(IRCR) | BYPASS_SDA_GLITCH_FIX);
	reg_write(ISR, EVENTS);
	/* SCL = (2457.6 MHz / 78) / (2 * 154 + 8), just below 100 kHz. */
	reg_write(IWCR, WAIT_COUNTS);
	reg_write(ILCR, (reg_read(ILCR) & ~STANDARD_LOAD_MASK) | STANDARD_LOAD);
	reg_write(ICR, MASTER);
}

static int p1_byte(uint32_t flags, uint8_t tx, uint8_t *rx)
{
	uint32_t ready = rx ? RX_FULL : TX_EMPTY;

	reg_write(ISR, EVENTS);
	if (!rx)
		reg_write(IDBR, tx);
	reg_write(ICR, MASTER | flags | TRANSFER);

	for (unsigned int i = 0; i < 1000; i += 5) {
		uint32_t status = reg_read(ISR);

		if (status & ERRORS)
			return report(ISR, status);
		if ((status & ready) && !(reg_read(ICR) & TRANSFER)) {
			if (!rx && (status & NO_ACK))
				return report(ISR, status);
			if (rx)
				*rx = reg_read(IDBR);
			reg_write(ISR, ready);
			return 0;
		}
		k1_udelay(5);
	}
	return report(ISR, reg_read(ISR));
}

static int p1_access(uint8_t reg, uint8_t *rx, uint8_t tx)
{
	if (wait_bits(ISR, BUSY, 0, 1000) ||
	    wait_bits(IBMR, LINES_HIGH, LINES_HIGH, 1000) ||
	    p1_byte(START, P1_ADDR << 1, 0) || p1_byte(0, reg, 0))
		return -1;

	if (rx) {
		if (p1_byte(START, (P1_ADDR << 1) | 1, 0) ||
		    p1_byte(STOP | NACK, 0, rx))
			return -1;
	} else if (p1_byte(STOP, tx, 0)) {
		return -1;
	}

	if (wait_bits(ISR, STOP_DETECTED | BUSY | ERRORS, STOP_DETECTED, 1000))
		return -1;
	reg_write(ISR, STOP_DETECTED);
	reg_write(ICR, MASTER);
	return 0;
}

static int set_cpu_voltage(void)
{
	uint8_t value;

	if (p1_access(BUCK1_CONTROL, &value, 0))
		return -1;
	if (!(value & BUCK_ENABLE))
		return report(BUCK1_CONTROL, value);
	if (p1_access(BUCK1_VSEL, &value, 0))
		return -1;
	if (value > BUCK1_1050MV)
		return report(BUCK1_VSEL, value);
	if (value != BUCK1_1050MV) {
		if (p1_access(BUCK1_VSEL, 0, BUCK1_1050MV))
			return -1;
		/* The specified ramp is 5 mV/us, one selector step per us. */
		k1_udelay(BUCK1_1050MV - value);
		if (p1_access(BUCK1_VSEL, &value, 0))
			return -1;
		if (value != BUCK1_1050MV)
			return report(BUCK1_VSEL, value);
	}
	return 0;
}

int k1_cpu_init(void)
{
	uint32_t config, control;

	p1_init();
	if (set_cpu_voltage()) {
		/* Release a failed transaction and leave TWSI8 usable for reset. */
		p1_init();
		return -1;
	}

	/* Use the existing 3.2 GHz profile. Never retune a shared PLL. */
	config = reg_read(PLL3_CONFIG);
	control = reg_read(PLL3_CONTROL);
	if (config != PLL3_3200_CONFIG)
		return report(PLL3_CONFIG, config);
	if ((control & ~PLL_ENABLE) != PLL3_3200_CONTROL)
		return report(PLL3_CONTROL, control);
	reg_write(PLL3_CONTROL, control | PLL_ENABLE);
	if (wait_bits(MPMU_STATUS, PLL3_LOCK, PLL3_LOCK, 3000))
		return -1;
	reg_write(PLL3_GATES, reg_read(PLL3_GATES) | PLL3_DIV2);
	if (wait_bits(PLL3_GATES, PLL3_DIV2, PLL3_DIV2, 1000))
		return -1;

	for (unsigned int i = 0; i < 2; i++) {
		uintptr_t addr = CPU_CLOCK(i);
		uint32_t mask = CORE_SOURCE | HIGH_BYPASS_DIV2;

		/* Keep the boot dividers for the cluster bus and TCM. */
		if (wait_bits(addr, CHANGE_REQUEST, 0, 10000))
			return -1;
		reg_write(addr, (reg_read(addr) & ~mask) | CORE_HIGH);
		reg_write(addr, reg_read(addr) | CHANGE_REQUEST);
		if (wait_bits(addr, mask | CHANGE_REQUEST, CORE_HIGH, 10000))
			return -1;
	}
	return 0;
}
