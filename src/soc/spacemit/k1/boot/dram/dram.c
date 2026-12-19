// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Copyright (C) 2023 Spacemit
 *
 * K1 LPDDR4X controller, PHY and frequency tables adapted from
 * spacemit-com/uboot-2022.10 7373eca5113a25b1b301f03b11f10839d80116bb,
 * drivers/ddr/spacemit/k1x/{lpddr4_silicon_init,ddr_freq,ddr_init}.c.
 * The board profile follows arch/riscv/dts/k1-x_spl.dts.
 */

#include <stdint.h>
#include <stddef.h>
#include <k1_training.h>

void k1_udelay(unsigned int us);
void *memcpy(void *dest, const void *src, size_t length);
void k1_putc(int ch);
void k1_hex(unsigned long value);
int k1_dram_init(void);

#define ARRAY_SIZE(x)	(sizeof(x) / sizeof((x)[0]))
#define BIT(n)		(1U << (n))
#define DDRC		0xc0000000U
#define DPHY		(DDRC + 0x40000)
#define PHY_COMMON	(DPHY + 0x3000)
#define PHY_SUB_B	0x200
#define PHY_FREQ_STRIDE	0x4000
#define MC_TABLE	0xf0000000U
#define MC_CONFIG2	0x304
#define MC_MR_DATA	(DDRC + 0x370)
#define MC_MR_CMD	(DDRC + 0x24)
#define MC_CMD		(DDRC + 0x20)
#define MC_DFI_CMD	(DDRC + 0x13d0)
#define MC_PHY_STATUS	(DDRC + 0x13fc)
#define BOTH_RANKS	(3U << 24)
#define NUM_RANKS	2
#define HYNIX_ID	6

#define APMU		0xd4282800U
#define CC_AP		(APMU + 0x004)
#define AP_IMR		(APMU + 0x098)
#define AP_ISR		(APMU + 0x0a0)
#define MC_HW_SLP_TYPE	(APMU + 0x0b0)
#define MCK_CTRL	(APMU + 0x0e8)
#define DFC_AP		(APMU + 0x180)
#define DFC_STATUS	(APMU + 0x188)
#define DFC_LEVEL(n)	(APMU + 0x190 + 4 * (n))
#define PHY_CTRL	(APMU + 0x398)
#define PHY_PLL1_CTRL	(APMU + 0x39c)
#define PHY_PLL_LDO	(APMU + 0x3a4)
#define PHY_CLOCK	(APMU + 0x3b4)
#define PHY_PLL_LOCKED	(BIT(16) | BIT(17))
#define PHY_PLL_ENABLE	(BIT(8) | BIT(9))
#define DCLK_BYPASS_RESET	BIT(21)
#define DCLK_REQ	BIT(22)
#define MCK_REQ		BIT(26)
#define AP_DCLK_DONE	BIT(15)
#define DFC_BUSY	BIT(0)
#define DFC_LEVEL_2400	6
#define TRAINING_BASE	0xc0832000UL
#define CACHE_LINE	64
#define TEST_BASE	0x00200000UL
#define TEST_BYTES	4096

static uint32_t reg_read(uintptr_t addr)
{
	uint32_t value = *(volatile uint32_t *)addr;

	__asm__ volatile ("fence iorw,iorw" ::: "memory");
	return value;
}

static void reg_write(uintptr_t addr, uint32_t value)
{
	*(volatile uint32_t *)addr = value;
	__asm__ volatile ("fence iorw,iorw" ::: "memory");
}

static void reg_update(uintptr_t addr, uint32_t clear, uint32_t set)
{
	reg_write(addr, (reg_read(addr) & ~clear) | set);
}

static int dram_error(uintptr_t addr, uint32_t value)
{
	k1_putc('M');
	k1_hex(addr);
	k1_putc(':');
	k1_hex(value);
	return -1;
}

static int wait_bits(uintptr_t addr, uint32_t mask, uint32_t expected)
{
	uint32_t value;

	for (unsigned int i = 0; i < 10000; i++) {
		value = reg_read(addr);
		if ((value & mask) == expected)
			return 0;
		k1_udelay(1);
	}
	return dram_error(addr, value);
}

static int init_clocks(void)
{
	/* Configure the DDR PLL for 2400 MT/s and start the PHY at half rate. */
	reg_update(PHY_PLL1_CTRL, 0xff00, 0);
	reg_update(PHY_PLL1_CTRL, 0, 0x3b00);
	reg_update(PHY_CLOCK, PHY_PLL_ENABLE, 0);
	reg_update(PHY_CLOCK, 0, BIT(11) | PHY_PLL_ENABLE);
	if (wait_bits(PHY_CLOCK, PHY_PLL_LOCKED, PHY_PLL_LOCKED))
		return -1;

	reg_write(PHY_CLOCK, 0x3b50);
	reg_write(MC_HW_SLP_TYPE, 0x40600400);
	reg_write(CC_AP, MCK_REQ);
	if (wait_bits(CC_AP, MCK_REQ, 0))
		return -1;

	reg_update(MCK_CTRL, 3, 0);
	reg_update(MCK_CTRL, 0, 3);
	return 0;
}

static int switch_training_rate(unsigned int point)
{
	/* Point 1 uses PLL2 at 1600 MT/s. Point 2 uses PLL1 at 2400 MT/s. */
	reg_update(AP_IMR, 0, BIT(4));
	reg_write(DDRC + 0x148, 0x80ac0000);
	reg_write(PHY_CLOCK, point == 1 ? 0x3b04 : 0x3b40);
	reg_write(MC_HW_SLP_TYPE, BIT(30) | DCLK_BYPASS_RESET | BIT(9) | (point << 3));
	reg_write(CC_AP, DCLK_REQ);
	return wait_bits(CC_AP, DCLK_REQ, 0);
}

static int set_operating_rate(void)
{
	/*
	 * Keep the PLL feedback and KVCO fields. Configure timing selector,
	 * voltage vote, dividers and PLL source for all hardware DFC levels.
	 * Data rates in MT/s: 600, 600, 800, 1066, 1200, 1600, 2400, 2666.
	 */
	static const uint16_t level[] = {
		0xc181, 0xc181, 0x8181, 0x8081, 0x4181, 0x4091, 0x01e2, 0x01e3,
	};
	uint32_t status;
	int ret = -1;

	for (unsigned int i = 0; i < ARRAY_SIZE(level); i++)
		reg_update(DFC_LEVEL(i), 0xf1ff, level[i]);

	if (((reg_read(DFC_STATUS) >> 1) & 7) == DFC_LEVEL_2400)
		return 0;

	reg_update(CC_AP, 0, BIT(18));
	reg_update(MC_HW_SLP_TYPE, BIT(10), 0);
	reg_update(AP_IMR, 0, AP_DCLK_DONE);
	if (wait_bits(DFC_STATUS, DFC_BUSY, 0))
		goto out;

	reg_write(DFC_AP, (DFC_LEVEL_2400 << 1) | BIT(0));
	k1_udelay(10);
	if (wait_bits(DFC_STATUS, DFC_BUSY, 0))
		goto out;
	for (unsigned int i = 0; i < 100; i++) {
		k1_udelay(10);
		status = reg_read(AP_ISR);
		if (status & AP_DCLK_DONE) {
			reg_update(AP_ISR, AP_DCLK_DONE | BIT(1), 0);
			ret = 0;
			goto out;
		}
	}
	dram_error(AP_ISR, status);
out:
	reg_update(AP_IMR, AP_DCLK_DONE, 0);
	if (!ret) {
		status = reg_read(DFC_STATUS);
		if (((status >> 1) & 7) != DFC_LEVEL_2400)
			return dram_error(DFC_STATUS, status);
	}
	return ret;
}

/* The timing banks must be programmed from point 3 down to point 0. */
static const uint32_t config2[] = {
	0xf0800400, 0xa0800400, 0x50800400, 0x00800400,
};

static void init_timings(unsigned int byte_mode)
{
	static const struct {
		uint16_t offset;
		uint32_t value[4];
	} timing[] = {
		{ 0x038c, { 0x00000030, 0x00430000, 0x00280018, 0x00280018 } },
		{ 0x0390, { 0x06400030, 0x05350028, 0x03200018, 0x03200018 } },
		{ 0x0394, { 0x80e001c0, 0x80a80151, 0x807000e0, 0x805400a8 } },
		{ 0x03fc, { 0x000c005e, 0x000c005e, 0x000c005e, 0x000c005e } },
		{ 0x0398, { 0x01cc01cc, 0x017f017f, 0x00e600e6, 0x00e600e6 } },
		{ 0x039c, { 0x00181818, 0x00141414, 0x000c0c0c, 0x000c0c0c } },
		{ 0x03a0, { 0x08180c0c, 0x07140a0a, 0x050c0606, 0x050c0606 } },
		{ 0x03a4, { 0x00000003, 0x00000003, 0x00000003, 0x00000003 } },
		{ 0x03a8, { 0x00000217, 0x00000213, 0x0000020c, 0x0000020c } },
		{ 0x03ac, { 0x30651d44, 0x36541838, 0x18330f22, 0x18330f22 } },
		{ 0x03b0, { 0x1120080f, 0x1c180a18, 0x110f080f, 0x110f080f } },
		{ 0x03b4, { 0x08001000, 0x08000e00, 0x08000800, 0x08000800 } },
		{ 0x03b8, { 0x00000c00, 0x00000e00, 0x00000600, 0x00000600 } },
		{ 0x03bc, { 0x02020404, 0x02020404, 0x02020404, 0x02020404 } },
		{ 0x03c0, { 0x10000004, 0x10000004, 0x00000003, 0x00000002 } },
		{ 0x03c4, { 0x00000006, 0x00000004, 0x00000003, 0x00000003 } },
		{ 0x03d8, { 0x00010190, 0x0000d94e, 0x00008190, 0x00008190 } },
		{ 0x034c, { 0x000c4090, 0x0007204a, 0x00030848, 0x00030848 } },
		{ 0x13e4, { 0x15000a02, 0x13000802, 0x0a000402, 0x0a000402 } },
		{ 0x13ec, { 0x0000046c, 0x00000450, 0x00000480, 0x00000480 } },
	};
	static const uint16_t config1[] = { 0x0e20, 0x0c18, 0x080e, 0x080e };
	static const uint32_t byte_phy[] = { 0x19000a02, 0x15000802, 0x0c000402, 0x0c000402 };
	static const uint32_t byte_mc[] = { 0x08001400, 0x08001000, 0x08000a00, 0x08000a00 };

	for (size_t i = 0; i < ARRAY_SIZE(config2); i++) {
		reg_write(DDRC + MC_CONFIG2, config2[i]);
		reg_write(DDRC + 0x300, config1[i]);
		reg_write(DDRC + 0x30c, i ? 0x9d194314 : 0x19194314);
		/* CA Vref 0x9d, DQ Vref 0x19, SoC ODT 60 ohms. */
		reg_update(DDRC + 0x30c, 0xffff7000, 0x9d194000);
		reg_write(DDRC + 0x310, i ? 0x00440000 : 0x20440000);
		reg_write(DDRC + 0x314, i ? 0x00440000 : 0x20440000);
		/* TX ODT 80 ohms, RX drive 60 ohms on both ranks. */
		reg_update(DDRC + 0x310, 0x007f0000, 0x00340000);
		reg_update(DDRC + 0x314, 0x007f0000, 0x00340000);
		for (size_t j = 0; j < ARRAY_SIZE(timing); j++)
			reg_write(DDRC + timing[j].offset, timing[j].value[i]);
	}
	reg_update(DDRC + 0x308, 0x0ff00000, 0x01000000);
	if (byte_mode) {
		for (size_t i = 0; i < ARRAY_SIZE(config2); i++) {
			reg_write(DDRC + MC_CONFIG2, config2[i]);
			reg_write(DDRC + 0x13e4, byte_phy[i]);
			reg_write(DDRC + 0x3b4, byte_mc[i]);
		}
	}
}

static void init_controller(unsigned int byte_mode)
{
	reg_write(DDRC + 0x44, 0x00040300);
	reg_write(DDRC + 0x48, 1);
	reg_write(DDRC + 0x64, 0x100d0803);
	reg_write(DDRC + 0x50, 0xff);
	reg_write(DDRC + 0x58, 0x3fd53fd5);
	reg_write(DDRC + 0x180, 0x00010200);
	reg_write(DDRC + 0x200, 0x100001);
	reg_write(DDRC + 0x204, 0);
	reg_write(DDRC + 0x208, 0x100001);
	reg_write(DDRC + 0x20c, 1);
	reg_write(DDRC + 0x080, 0);
	reg_write(DDRC + 0xa00, 0);
	reg_write(DDRC + 0xac0, 0);
	reg_write(DDRC + 0xacc, 0xffffffff);
	reg_write(DDRC + 0x220, 0x05030732);
	reg_write(DDRC + 0x224, 0x05030732);
	reg_write(DDRC + 0x2c0, 0x14008000);
	reg_write(DDRC + 0x2c4, 0xb8);
	reg_write(DDRC + 0x2c8, 0xffff);
	reg_update(DDRC + 0x2c8, BIT(17), 0);
	reg_write(DDRC + 0x2cc, 0x200);
	init_timings(byte_mode);
	reg_update(DDRC + MC_CONFIG2, 0xf0000000, 0);
	reg_write(DDRC + 0x380, 0x30d400);
	reg_write(DDRC + 0x384, 0x4e200);
	reg_write(DDRC + 0x388, 0xc800000);
	reg_update(DDRC + 0x13e0, 0, 0);
}

static void update_phy_banks(unsigned int offset, uint32_t clear, uint32_t set)
{
	uintptr_t addr = PHY_COMMON + offset;
	uint32_t value = (reg_read(addr) & ~clear) | set;

	for (unsigned int sub = 0; sub < 2; sub++)
		for (unsigned int i = 0; i < 4; i++)
			reg_write(addr + sub * PHY_SUB_B + i * PHY_FREQ_STRIDE, value);
}

static void init_phy(unsigned int byte_mode, unsigned int manufacturer)
{
	uint32_t value;

	reg_update(PHY_PLL_LDO, 0xff00, 0);
	reg_update(PHY_PLL_LDO, 0, 0xf00);
	reg_update(PHY_CTRL, 0, 3 << 10);
	reg_write(PHY_COMMON, 0);
	reg_write(PHY_COMMON + PHY_SUB_B, 0);
	reg_write(PHY_COMMON, 1);
	reg_write(PHY_COMMON + PHY_SUB_B, 1);
	for (unsigned int i = 0; i < 4; i++)
		reg_write(DPHY + 0x64 + i * PHY_FREQ_STRIDE, 0x4349);

	/* Data strobe, 40-ohm TX, 60-ohm RX and DQ/DQS reference voltage. */
	update_phy_banks(0x04, 0xf000, BIT(11) | BIT(13) | BIT(15));
	update_phy_banks(0x0c, 0xff00, 0xd800);
	update_phy_banks(0x0c, 0x003f0000, 0x00240000);
	update_phy_banks(0x04, 0xffff0000, 0x55550000);
	if (byte_mode && manufacturer == HYNIX_ID) {
		/* Two x8 Hynix ranks need CLK/CA termination. */
		update_phy_banks(0x08, 0xff00, 0xd800);
		for (size_t i = 0; i < ARRAY_SIZE(config2); i++) {
			reg_write(DDRC + MC_CONFIG2, config2[i]);
			reg_update(DDRC + 0x310, 0, BIT(29) | BIT(23));
			reg_update(DDRC + 0x314, 0, BIT(29) | BIT(23));
			reg_update(DDRC + 0x30c, 0xff000000, 0x19000000);
		}
	}

	value = (reg_read(PHY_COMMON + 0x14) & 0xff9fffef) | (3 << 21);
	for (unsigned int i = 0; i < 4; i++) {
		reg_write(PHY_COMMON + i * PHY_FREQ_STRIDE + 0x14, value);
		reg_write(PHY_COMMON + PHY_SUB_B + i * PHY_FREQ_STRIDE + 0x14, value);
	}
	value = reg_read(PHY_COMMON + 0x10) | BIT(28);
	for (unsigned int i = 0; i < 4; i++) {
		reg_write(PHY_COMMON + i * PHY_FREQ_STRIDE + 0x10, value);
		reg_write(PHY_COMMON + PHY_SUB_B + i * PHY_FREQ_STRIDE + 0x10, value);
	}
	reg_write(PHY_COMMON + 0x30, 0x1077);
	reg_write(DPHY + 0x10024, 0);
	reg_update(DPHY + 0x10000, 0, 1);
}

static int init_device(unsigned int byte_mode, unsigned int manufacturer)
{
	static const uint8_t first_mrs[] = { 1, 2, 13, 3, 22 };
	static const uint8_t last_mrs[] = { 12, 14, 11, 23 };

	init_controller(byte_mode);
	init_phy(byte_mode, manufacturer);
	reg_write(MC_DFI_CMD, 0x10000001 | BOTH_RANKS);
	if (wait_bits(MC_PHY_STATUS, BIT(31), BIT(31)))
		return -1;

	reg_write(MC_DFI_CMD, 0x10000100 | BOTH_RANKS);
	reg_write(MC_CMD, 0x10000001 | BOTH_RANKS);
	if (wait_bits(DDRC + 8, 0x11, 0x11))
		return -1;

	for (size_t i = 0; i < ARRAY_SIZE(first_mrs); i++)
		reg_write(MC_MR_CMD, 0x10020000 | BOTH_RANKS | first_mrs[i]);
	reg_write(MC_CMD, 0x11002000);
	reg_write(MC_CMD, 0x11001000);
	reg_write(MC_CMD, 0x12002000);
	reg_write(MC_CMD, 0x12001000);
	for (size_t i = 0; i < ARRAY_SIZE(last_mrs); i++)
		reg_write(MC_MR_CMD, 0x10020000 | BOTH_RANKS | last_mrs[i]);
	return 0;
}

/* Micro-operations in the controller's frequency change and restore tables. */
struct mc_op {
	uint32_t target;
	uint32_t value;
};

static void table_op(unsigned int index, uint32_t target, uint32_t value)
{
	reg_write(MC_TABLE + 0x74, value);
	reg_write(MC_TABLE + 0x78, target);
	reg_write(MC_TABLE + 0x70, index);
}

static void init_dfc_table(unsigned int size_mb)
{
	static const struct mc_op start[] = {
		{ 0x00000044, 0x00040303 },
		{ 0x00000020, 0x13000008 },
		{ 0x00000028, 0x13010000 },
		{ 0x00000024, 0x1302000d },
		{ 0x00000024, 0x13020001 },
		{ 0x00000024, 0x13020002 },
		{ 0x00000024, 0x13020003 },
		{ 0x00000024, 0x1302000b },
		{ 0x00000024, 0x1302000c },
		{ 0x00000024, 0x1302000e },
		{ 0x00000024, 0x13020016 },
		{ 0x00000028, 0x13008000 },
		{ 0x00000024, 0x1302000d },
		{ 0x00000020, 0x13000010 },
		{ 0x00002008, 0x00000002 },
		{ 0x00002008, 0x00000002 },
		{ 0x000013d0, 0x13000001 },
		{ 0x000033fc, 0x00008000 },
		{ 0x000033fc, 0x00000000 },
		{ 0x00010044, 0x00040303 },
		{ 0x000013d0, 0x10000100 },
		{ 0x000033fc, 0x00008000 },
		{ 0x000033fc, 0x00008000 },
		{ 0x00000020, 0x13000004 },
		{ 0x00000024, 0x1302000d },
	};
	static const struct mc_op finish[] = {
		{ 0x00000044, 0x00040b43 },
		{ 0x00000020, 0x13000010 },
		{ 0x00002008, 0x00000002 },
		{ 0x00002008, 0x00000002 },
		{ 0x000013d0, 0x13000001 },
		{ 0x000033fc, 0x00008000 },
		{ 0x000033fc, 0x00000000 },
		{ 0x00010044, 0x00040b43 },
		{ 0x000013d0, 0x10000100 },
		{ 0x000033fc, 0x00008000 },
		{ 0x000033fc, 0x00008000 },
		{ 0x00000024, 0x1302000d },
	};
	unsigned int index = 0;

	for (size_t i = 0; i < ARRAY_SIZE(start); i++)
		table_op(index++, start[i].target, start[i].value);
	if (size_mb == 16384)
		table_op(index++, 0x24, 0x13020095);
	table_op(index++, 0x2008, 2);
	table_op(index++, 0x2008, 0);
	table_op(index, 0x20044, 0x40380);
	table_op(0x12e, 0x20044, 0x40380);

	index = 0x180;
	for (size_t i = 0; i < ARRAY_SIZE(finish); i++)
		table_op(index++, finish[i].target, finish[i].value);
	if (size_mb == 16384)
		table_op(index++, 0x24, 0x13020095);
	table_op(index++, 0x2008, 2);
	table_op(index++, 0x2008, 0);
	table_op(index, 0x20044, 0x40b00);
}

static void init_restore_table(void)
{
	static const uint16_t config[] = {
		0x048, 0x054, 0x058, 0x060, 0x064, 0x148, 0x14c, 0x200,
		0x204, 0x208, 0x20c, 0x220, 0x224, 0x2c4, 0x2c0, 0x380,
		0x384, 0x388, 0x080, 0xa00, 0xac0, 0xacc,
	};
	static const uint16_t timings[] = {
		0x300, 0x30c, 0x310, 0x314, 0x38c, 0x390, 0x394, 0x398,
		0x39c, 0x3a0, 0x3a4, 0x3a8, 0x3ac, 0x3b0, 0x3b4, 0x3b8,
		0x3bc, 0x3c0, 0x3c4, 0x400, 0x3d8, 0x34c, 0x13e4, 0x13ec,
	};
	static const struct mc_op restore[] = {
		{ 0x000013e0, 0x00020200 },
		{ 0x000013d0, 0x13000010 },
		{ 0x000033fc, 0x00010000 },
		{ 0x000033fc, 0x00010000 },
		{ 0x00000020, 0x13000008 },
		{ 0x00000020, 0x13000004 },
		{ 0x00000028, 0x13020000 },
		{ 0x000013d0, 0x13000001 },
		{ 0x000033fc, 0x00008000 },
		{ 0x000033fc, 0x00008000 },
		{ 0x000013d0, 0x10000100 },
		{ 0x000033fc, 0x00008000 },
		{ 0x000033fc, 0x00008000 },
		{ 0x00000024, 0x1302000d },
		{ 0x00000024, 0x13020003 },
	};
	unsigned int index = 0x200;
	uint32_t control = reg_read(MC_TABLE + 0x44);
	uint32_t saved;

	table_op(index++, 0x10044, control | BIT(2) | BIT(12));
	for (size_t i = 0; i < ARRAY_SIZE(config); i++)
		table_op(index++, config[i], reg_read(MC_TABLE + config[i]));

	saved = reg_read(MC_TABLE + MC_CONFIG2);
	for (unsigned int i = 0; i < 4; i++) {
		uint32_t selector = (saved & 0x0fffffff) | (i * 0x50000000U);

		reg_write(MC_TABLE + MC_CONFIG2, selector);
		table_op(index++, MC_CONFIG2, selector & ~0x30000000U);
		for (size_t j = 0; j < ARRAY_SIZE(timings); j++)
			table_op(index++, timings[j], reg_read(MC_TABLE + timings[j]));
	}
	for (size_t i = 0; i < ARRAY_SIZE(restore); i++)
		table_op(index++, restore[i].target, restore[i].value);
	table_op(index, 0x20044, control);

	reg_write(MC_TABLE + 0x50104, 0x1100);
	reg_write(MC_TABLE + 0x50108, 0x10000);
	reg_write(MC_TABLE + 0x50100, 0x20);
	reg_write(MC_TABLE + 0x50104, 0xff);
	reg_write(MC_TABLE + 0x50108, 0x1001c);
	reg_write(MC_TABLE + 0x50100, 0x21);
	reg_write(MC_TABLE + 0x50104, 0);
	reg_write(MC_TABLE + 0x50108, 0x5001c);
	reg_write(MC_TABLE + 0x50100, 0x22);
	reg_write(MC_TABLE + MC_CONFIG2, saved);
}

static int read_mr(unsigned int rank, unsigned int channel, unsigned int mr)
{
	reg_write(MC_MR_CMD, 0x10010000 | ((rank + 1) << 24) | (channel << 18) | mr);
	if (wait_bits(MC_MR_DATA, BIT(31), BIT(31)))
		return -1;

	return reg_read(MC_MR_DATA) & 0xff;
}

static int read_geometry(void)
{
	/* LPDDR4 MR8 bits 5:2 encode density. An x8 channel uses two devices. */
	static const uint16_t mib[] = { 256, 384, 512, 768, 1024, 1536, 2048 };
	int first = -1;

	for (unsigned int rank = 0; rank < NUM_RANKS; rank++) {
		for (unsigned int channel = 0; channel < 2; channel++) {
			int mr8 = read_mr(rank, channel, 8);

			if (mr8 < 0)
				return -1;
			if (first >= 0 && first != mr8)
				return dram_error(MC_MR_DATA, mr8);
			first = mr8;
		}
	}
	unsigned int width = first >> 6;
	unsigned int density = (first >> 2) & 0xf;

	if (density >= ARRAY_SIZE(mib) || width > 1)
		return dram_error(MC_MR_DATA, first);
	return (mib[density] << width) * 2 * NUM_RANKS;
}

static int set_mapping(unsigned int size_mb, unsigned int mr8)
{
	/* The two ranks use identical row, column and bank geometry. */
	static const uint8_t rows[] = { 14, 15, 15, 16, 16, 17, 17 };
	unsigned int density = (mr8 >> 2) & 0xf;
	unsigned int rank_mb = size_mb / NUM_RANKS;
	unsigned int code = 0xd;
	unsigned int row;
	uint32_t geometry;

	if (density >= ARRAY_SIZE(rows) || (mr8 >> 6) > 1)
		return -1;
	while (code < 0x11 && (512U << (code - 0xd)) < rank_mb)
		code++;
	if ((512U << (code - 0xd)) != rank_mb)
		return -1;

	/* Row field 1 means 11 bits. Column field 3 means 10 bits, bank 2 means 8. */
	row = rows[density] + (mr8 >> 6);
	geometry = ((row - 10) << 8) | (3 << 4) | 2;
	reg_update(DDRC + 0x200, ~0x0060ffffU, code << 16);
	reg_write(DDRC + 0x204, 0);
	reg_update(DDRC + 0x208, ~0x0060ffffU, ((rank_mb >> 3) << 23) | (code << 16));
	reg_write(DDRC + 0x20c, rank_mb >> 12);
	reg_update(DDRC + 0x220, 0xff3, geometry);
	reg_update(DDRC + 0x224, 0xff3, geometry);
	return 0;
}

static void flush_range(uintptr_t base, size_t bytes)
{
	__asm__ volatile ("fence rw,rw" ::: "memory");
	for (uintptr_t line = base; line < base + bytes; line += CACHE_LINE)
		__asm__ volatile (".option push\n"
				  ".option arch,+zicbom\n"
				  "cbo.flush 0(%0)\n"
				  ".option pop" : : "r"(line) : "memory");
	__asm__ volatile ("fence rw,rw" ::: "memory");
}

static int training_log(const char *format, ...)
{
	(void)format;
	return 0;
}

static void train(unsigned int point)
{
	/* The vendor SRAM routine takes the MC base, ranks, point and log hook. */
	static uint64_t parameters[1024 / sizeof(uint64_t)];
	uint64_t args[] = {
		DDRC, NUM_RANKS, point, (uintptr_t)training_log, (uintptr_t)parameters,
	};
	void (*entry)(void *) = (void (*)(void *))TRAINING_BASE;

	_Static_assert(sizeof(lpddr4_training_img) == 19416, "Unexpected K1 training image");
	memcpy((void *)TRAINING_BASE, lpddr4_training_img, sizeof(lpddr4_training_img));
	flush_range(TRAINING_BASE, sizeof(lpddr4_training_img));
	__asm__ volatile ("fence.i" ::: "memory");
	entry(args);
}

/* Test a page of the future payload area before loading any images. */
static int test_memory(void)
{
	volatile uint32_t *page = (volatile uint32_t *)TEST_BASE;

	for (unsigned int pass = 0; pass < 2; pass++) {
		uint32_t mask = pass ? UINT32_MAX : 0;

		for (size_t i = 0; i < TEST_BYTES / sizeof(*page); i++)
			page[i] = (uint32_t)(uintptr_t)&page[i] ^ mask;
		flush_range(TEST_BASE, TEST_BYTES);
		for (size_t i = 0; i < TEST_BYTES / sizeof(*page); i++) {
			uint32_t value = page[i];

			if (value != ((uint32_t)(uintptr_t)&page[i] ^ mask))
				return dram_error((uintptr_t)&page[i], value);
		}
	}
	return 0;
}

int k1_dram_init(void)
{
	int size_mb, mr8, manufacturer;

	if (init_clocks() || init_device(0, 0))
		return -1;
	train(0);
	size_mb = read_geometry();
	if (size_mb < 0)
		return -1;
	mr8 = read_mr(0, 0, 8);
	if (mr8 < 0)
		return -1;
	manufacturer = read_mr(0, 0, 5);
	if (manufacturer < 0)
		return -1;

	if (mr8 >> 6) {
		reg_update(MC_HW_SLP_TYPE, DCLK_BYPASS_RESET, 0);
		k1_udelay(100);
		reg_update(MC_HW_SLP_TYPE, 0, DCLK_BYPASS_RESET);
		k1_udelay(100);
		if (init_device(1, manufacturer))
			return -1;
	}
	if (set_mapping(size_mb, mr8))
		return -1;

	init_dfc_table(size_mb);
	init_restore_table();
	train(0);
	for (unsigned int point = 1; point <= 2; point++) {
		if (switch_training_rate(point))
			return -1;
		train(point);
	}

	if (size_mb == 16384)
		reg_write(MC_MR_CMD, 0x13020095);
	if (switch_training_rate(2) || set_operating_rate())
		return -1;
	return test_memory();
}
