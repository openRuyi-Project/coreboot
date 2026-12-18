/* SPDX-License-Identifier: GPL-2.0-only */
#include <device/i2c_simple.h>
#include <device/mmio.h>
#include <mainboard/power.h>
#include <soc/addressmap.h>

#define CTF2301_BUS		6
#define CTF2301_ADDRESS		0x4c
#define CTF2301_CONFIG_ENHANCED	0x45
#define CTF2301_HIGH_RES	(1U << 4)
#define CTF2301_CONFIG_FAN	0x4a
#define CTF2301_MANUAL		(1U << 5)
#define CTF2301_SLOW_CLOCK	(1U << 3)
#define CTF2301_PWM_VALUE	0x4c
#define CTF2301_PWM_FREQ	0x4d
#define CTF2301_DIVIDER_MASK	0x1f

static int ctf2301_read(uint8_t reg, uint8_t *value)
{
	return i2c_readb(CTF2301_BUS, CTF2301_ADDRESS, reg, value);
}

static int ctf2301_write(uint8_t reg, uint8_t value)
{
	return i2c_writeb(CTF2301_BUS, CTF2301_ADDRESS, reg, value);
}

int com260_fan_init(void)
{
	uint8_t config, divider, enhanced, duty;
	uint8_t full = 0x3f;

	/* GPIO7/8 share the 3.3 V GPIO1 domain on the module. */
	write32((void *)K3_IO_POWER_KEY, 0xbaba);
	__sync_synchronize();
	write32((void *)(K3_IO_POWER_KEY + 4), 0xeb10);
	__sync_synchronize();
	write32((void *)(K3_IO_POWER_BASE + 4), 0);
	__sync_synchronize();
	for (unsigned int pin = 7; pin <= 8; pin++) {
		/* TWSI6, pull-up, 25 mA at 3.3 V, edge detection disabled. */
		clrsetbits32((void *)(uintptr_t)(K3_MFPR_BASE + 4 * pin), 0xff77,
			     6 | (1U << 6) | (8U << 9) | (6U << 13));
	}

	if (ctf2301_read(CTF2301_CONFIG_FAN, &config))
		return -1;
	if (!(config & CTF2301_MANUAL)) {
		if (ctf2301_write(CTF2301_CONFIG_FAN, config | CTF2301_MANUAL) ||
		    ctf2301_read(CTF2301_CONFIG_FAN, &config) || !(config & CTF2301_MANUAL))
			return -1;
	}

	/* Only the fast clock with divider 8 supports eight-bit duty. */
	if (ctf2301_read(CTF2301_PWM_FREQ, &divider))
		return -1;
	if (!(config & CTF2301_SLOW_CLOCK) && (divider & CTF2301_DIVIDER_MASK) == 8) {
		if (ctf2301_read(CTF2301_CONFIG_ENHANCED, &enhanced))
			return -1;
		if (enhanced & CTF2301_HIGH_RES)
			full = 0xff;
	}

	if (ctf2301_write(CTF2301_PWM_VALUE, full) ||
	    ctf2301_read(CTF2301_PWM_VALUE, &duty))
		return -1;
	return duty == full ? 0 : -1;
}
