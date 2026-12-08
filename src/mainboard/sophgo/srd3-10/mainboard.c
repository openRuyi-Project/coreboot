// SPDX-License-Identifier: GPL-2.0-only
#include <bootstate.h>
#include <cbfs.h>
#include <commonlib/device_tree.h>
#include <console/console.h>
#include <device/device.h>
#include <device/mmio.h>
#include <mcall.h>
#include <soc/addressmap.h>
#include <soc/pcie.h>

/* FSBL stores the management controller board type minus 0xb0. */
#define SRD3_10_BOARD_ID 0x02

static void identify_board(void *unused)
{
	uint32_t id = read32((void *)SG2044_FSBL_BOARD_ID);

	if (id != SRD3_10_BOARD_ID)
		die("Unsupported SG2044 board ID %#x", id);
	printk(BIOS_INFO, "SG2044 board %#x: SRD3-10\n", id);
}
BOOT_STATE_INIT_ENTRY(BS_PRE_DEVICE, BS_ON_ENTRY, identify_board, NULL);

static void load_board_fdt(void *unused)
{
	void *fdt = cbfs_map("sg2044-sophgo-srd3-10.dtb", NULL);

	if (!fdt || !fdt_is_valid(fdt))
		die("Missing SRD3-10 device tree");
	for (int i = 0; i < CONFIG_MAX_CPUS; i++)
		OTHER_HLS(i)->fdt = fdt;
}
BOOT_STATE_INIT_ENTRY(BS_WRITE_TABLES, BS_ON_EXIT, load_board_fdt, NULL);

static void init_pcie_slots(void *unused)
{
	/* C2C, wrapper, PERST# GPIO, physical slot, first PHY, lanes */
	static const struct sg2044_pcie_slot srd3_10[] = {
		{ 0, 0, 6, 2, 0, 8 }, { 0, 1, 2, 1, 0, 8 }, { 1, 0, 20, 3, 0, 8 },
		{ 1, 1, 22, 4, 0, 8 }, { 2, 0, 7, 5, 0, 8 },
	};

	sg2044_pcie_init(srd3_10, ARRAY_SIZE(srd3_10));
}
BOOT_STATE_INIT_ENTRY(BS_DEV_INIT, BS_ON_ENTRY, init_pcie_slots, NULL);

static void mainboard_init(void *unused)
{
	/* The SRD3-10 PHY supplies the RGMII receive delay. */
	setbits32((void *)SG2044_TOP_MISC_CONTROL, SG2044_RGMII0_DISABLE_RX_DELAY);
}

struct chip_operations mainboard_ops = {
	.init = mainboard_init,
};
