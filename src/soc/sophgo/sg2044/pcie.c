/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Adapted from SOPHGO's SG2044 PcieInitPei.
 * Copyright (c) 2024, SOPHGO Inc. All rights reserved.
 */
#include <commonlib/helpers.h>
#include <console/console.h>
#include <delay.h>
#include <device/mmio.h>
#include <soc/pcie.h>
#include <timer.h>

#define GPIO0		0x7040009000ULL
#define CLOCKS		0x7050002000ULL
#define C2C_BASE	0x6c00000000ULL
#define C2C_STRIDE	0x04000000
#define DBI2_OFFSET	0x100000
#define DBI_RO_WR_EN	0x8bc
#define PERST_HOLD_MS	100

struct port {
	const struct sg2044_pcie_slot *config;
	uintptr_t c2c;
	uintptr_t dbi;
	uintptr_t sii;
	uintptr_t ctrl;
	uintptr_t phy;
	uintptr_t top;
	uintptr_t wrapper;
	uintptr_t msi;
	unsigned int half_stride;
	bool started;
	bool link_up;
};

static inline void wr(uintptr_t reg, uint32_t value)
{
	write32((void *)reg, value);
}

static inline uint32_t rd(uintptr_t reg)
{
	return read32((void *)reg);
}

static inline void update(uintptr_t reg, uint32_t clear, uint32_t set)
{
	clrsetbits32((void *)reg, clear, set);
}

static void describe_port(struct port *p, const struct sg2044_pcie_slot *slot)
{
	uintptr_t c2c = C2C_BASE + (uintptr_t)slot->c2c * C2C_STRIDE;
	uintptr_t app = c2c + (slot->wrapper ? 0xc0000 : 0x780000);
	uintptr_t dbi = c2c + (slot->wrapper ? 0 : 0x400000);

	p->config = slot;
	p->half_stride = slot->wrapper ? 0xec0000 : 0x400000;
	app += slot->phy * p->half_stride;
	p->c2c = c2c;
	p->dbi = dbi + slot->phy * (slot->wrapper ? 0xc00000 : 0x400000);
	p->sii = app + 0x400;
	p->ctrl = app + 0xc00;
	p->phy = c2c + 0x781000 + 0x800000 * slot->wrapper;
	p->top = c2c + 0x7d0000;
	p->wrapper = c2c + 0xf82000 + 0x500 * slot->wrapper;
	p->msi = p->wrapper + 0x400;
}

/* The SerDes mode and both PHY resets belong to the wrapper. */
static void setup_phy_wrapper(const struct port *p)
{
	uintptr_t ctrl0 = p->ctrl - p->config->phy * p->half_stride;
	static const unsigned int eq_banks[] = {
		0x974, 0x994, 0xa14, 0xa34, 0xa54, 0xa74, 0xa94,
	};

	update(p->phy, 7, p->config->lanes == 4 ? 1 : 0);	/* x4+x4 or x8 */
	update(p->phy + 0x90c, 0, BIT(23));
	for (unsigned int i = 0; i < 2; i++) {
		update(p->phy + 0x60 + i * 16, BIT(5) | BIT(6), 0);
		update(p->phy + 0x54 + i * 16, 0, BIT(26) | BIT(28));
	}
	for (size_t i = 0; i < ARRAY_SIZE(eq_banks); i++)
		for (unsigned int lane = 0; lane < 4; lane++)
			wr(p->phy + eq_banks[i] + lane * 4, 0x20002);
	for (unsigned int i = 0; i < 2; i++)
		update(ctrl0 + i * p->half_stride + 0x50, BIT(1), 0);
	udelay(1);
	for (unsigned int i = 0; i < 2; i++)
		update(ctrl0 + i * p->half_stride + 0x50, 0, BIT(1));
	udelay(1);
	for (unsigned int i = 0; i < 2; i++)
		update(ctrl0 + i * p->half_stride + 0x50, 0, BIT(0));
}

static void setup_axi_route(const struct port *p)
{
	/* CPU/server mode uses the RNI path for inbound transactions. */
	for (unsigned int off = 4; off <= 0x20; off += 4)
		wr(p->top + off, (off == 0x14 || off == 0x18) ? 0 : UINT32_MAX);
	wr(p->top + 0x24, p->c2c);
	wr(p->top + 0x28, p->c2c >> 32);
	wr(p->top + 0x2c, p->c2c + 0x1ffffff);
	wr(p->top + 0x30, (p->c2c + 0x1ffffff) >> 32);
	wr(p->top + 0xcc, 0xf0000);
}

static void setup_equalization(uintptr_t dbi)
{
	/* Pre-cursor, main cursor and post-cursor for the 11 TX presets. */
	static const uint8_t presets[][3] = {
		{0, 36, 12}, {0, 40, 8}, {0, 38, 10}, {0, 42, 6}, {0, 48, 0},
		{4, 44, 0}, {6, 42, 0}, {5, 34, 9}, {6, 36, 6}, {8, 40, 0},
		{0, 32, 16},
	};
	for (unsigned int gen = 0; gen < 3; gen++) {
		update(dbi + 0x890, 3U << 24, gen << 24);
		update(dbi + 0x894, 0xfff, 16 | (48 << 6));
		for (unsigned int i = 0; i < ARRAY_SIZE(presets); i++) {
			update(dbi + 0x89c, 0xf, i);
			update(dbi + 0x898, 0x3ffff, presets[i][0] |
			       (presets[i][1] << 6) | (presets[i][2] << 12));
		}
	}
}

static bool start_link(const struct port *p)
{
	uintptr_t dbi = p->dbi;
	unsigned int first_phy = p->config->phy;
	unsigned int end_phy = first_phy + p->config->lanes / 4;
	uintptr_t radm_status = p->ctrl + (first_phy ? 0xe8 : 0xfc);
	uint32_t radm_idle = first_phy ? BIT(21) : BIT(29);

	for (unsigned int i = first_phy; i < end_phy; i++) {
		if (!wait_us(100000, rd(p->phy + 0x60 + i * 16) & BIT(10)))
			return false;
	}
	for (unsigned int i = first_phy; i < end_phy; i++)
		update(p->phy + 0x60 + i * 16, 0, BIT(9));
	if (!wait_ms(1000, rd(p->sii + 0x5c) & BIT(8)) ||
	    !wait_ms(1000, rd(radm_status) & radm_idle))
		return false;

	update(p->sii + 0x50, 0x1e00, 4 << 9);	/* Root complex */
	update(dbi + 0x80c, 0, BIT(17));
	update(dbi + 0xa0, 0xf, 5);	/* Target Gen5 */
	wr(dbi + 0x118, 0x3e0);
	setup_equalization(dbi);
	update(dbi + 0x8c0, 0x3f, p->config->lanes);
	update(dbi + 0x1c0, 0, BIT(0));

	update(dbi + DBI_RO_WR_EN, 0, BIT(0));
	static const unsigned int offsets[] = { 0x10, 0x14, 0x18, 0x20 };
	for (size_t i = 0; i < ARRAY_SIZE(offsets); i++) {
		wr(dbi + offsets[i], 0);
		wr(dbi + DBI2_OFFSET + offsets[i], 0);
	}
	wr(dbi, 0x20441f1c);
	if (p->config->lanes == 4) {
		update(dbi + 0x710, 0x3f << 16, 7 << 16);	/* x4 link mode */
		update(dbi + 0x80c, 0x1f << 8, 4 << 8);		/* Active lanes */
		update(dbi + 0x7c, 0x3f << 4, 4 << 4);		/* Max link width */
	}
	if (p->c2c == C2C_BASE)
		update(dbi + 0x330, BIT(31), 0);
	update(dbi + 0x70, BIT(24), p->config->slot ? BIT(24) : 0);
	wr(dbi + 0x84, p->config->slot << 19);
	update(dbi + DBI_RO_WR_EN, BIT(0), 0);
	update(p->sii + 0x58, 0, BIT(0));	/* Start LTSSM */
	return true;
}

static void finish_link(const struct port *p)
{
	update(p->top + 0x54, 0, BIT(2 + p->config->wrapper + 2 * p->config->phy));
	update(p->ctrl + 0xa0, 0, 0x1e);
	update(p->top + 0x60, 0x1e, 0);
	update(p->dbi + DBI_RO_WR_EN, 0, BIT(0));
	update(p->dbi + 0x74, 7, 3);
	update(p->dbi + DBI_RO_WR_EN, BIT(0), 0);
	/* 16-bit writes leave the adjacent PCIe Device Status W1C bits alone. */
	clrbits16((void *)(p->dbi + 0x78), (7 << 12) | (7 << 5));
	for (unsigned int i = 0; i < 2; i++) {
		wr(p->wrapper + i * 8, p->msi);
		wr(p->wrapper + i * 8 + 4, p->msi >> 32);
	}
	wr(p->wrapper + 0x10, 0x7ee0);
	wr(p->wrapper + 0x14, 0);
	update(p->wrapper + 0x6c, 0xfU << 28, 9U << 28);
	update(p->wrapper + 0x1c, 0xfU << 28, 9U << 28);
	update(p->wrapper + 0x24, 0xfU << 28, 9U << 28);
}

void sg2044_pcie_init(const struct sg2044_pcie_slot *slots, size_t count)
{
	/* Two C2Cs with four root ports each, plus two root ports on the CXP. */
	struct port ports[10] = {};
	struct stopwatch sw;
	uint32_t perst = 0, c2cs = 0, wrappers = 0;
	unsigned int pending = 0;

	if (!count || count > ARRAY_SIZE(ports))
		return;
	update(CLOCKS + 8, 0, BIT(15));	/* PCIe core clock */
	update(CLOCKS + 4, 0, BIT(19));	/* GPIO APB clock */
	for (size_t i = 0; i < count; i++) {
		uint32_t wrapper = BIT(2 * slots[i].c2c + slots[i].wrapper);

		describe_port(&ports[i], &slots[i]);
		if (!(wrappers & wrapper)) {
			setup_phy_wrapper(&ports[i]);
			wrappers |= wrapper;
		}
		perst |= BIT(slots[i].perst_gpio);
	}
	update(GPIO0, perst, 0);
	update(GPIO0 + 4, 0, perst);
	mdelay(PERST_HOLD_MS);
	update(GPIO0, 0, perst);
	udelay(20);

	for (size_t i = 0; i < count; i++) {
		if (!(c2cs & BIT(slots[i].c2c))) {
			setup_axi_route(&ports[i]);
			c2cs |= BIT(slots[i].c2c);
		}
		ports[i].started = start_link(&ports[i]);
		if (ports[i].started)
			pending++;
		else
			printk(BIOS_WARNING, "PCIe C2C%u wrapper %u PHY%u: controller not ready\n",
			       slots[i].c2c, slots[i].wrapper, slots[i].phy);
	}
	/* Poll all trained controllers together, including empty slots. */
	stopwatch_init_msecs_expire(&sw, 1000);
	while (pending && !stopwatch_expired(&sw)) {
		for (size_t i = 0; i < count; i++) {
			if (ports[i].started && !ports[i].link_up &&
			    (rd(ports[i].sii + 0xb4) & 0xc0) == 0xc0) {
				ports[i].link_up = true;
				pending--;
			}
		}
		if (pending)
			udelay(20);
	}
	/*
	 * These registers are local to the clocked root port. Finish their
	 * setup also for a link that comes up during DXE enumeration.
	 */
	for (size_t i = 0; i < count; i++)
		if (ports[i].started)
			finish_link(&ports[i]);
}
