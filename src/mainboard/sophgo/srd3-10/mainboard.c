// SPDX-License-Identifier: GPL-2.0-only
#include <bootstate.h>
#include <cbfs.h>
#include <commonlib/device_tree.h>
#include <console/console.h>
#include <delay.h>
#include <device/mmio.h>
#include <mcall.h>
#include <soc/addressmap.h>
#include <soc/pcie.h>
#include <soc/smbus.h>

/* FSBL stores the management controller board type minus 0xb0. */
#define SRD3_BOARD_ID		0x02
#define BMC_SSIF_ADDR		0x10
#define SSIF_REQUEST		0x02
#define SSIF_RESPONSE		0x03
#define IPMI_APP_REQUEST	0x18
#define IPMI_APP_RESPONSE	0x1c
#define IPMI_GET_DEVICE_ID	0x01
#define MCU_ADDR		0x17
#define MCU_BOARD_TYPE		0
#define MCU_TYPE_BM1690_EVB	0xb2

enum srd3_model { SRD3_10 = 10, SRD3_12 = 12 };
static enum srd3_model board_model;

/* Only an address NACK on the request can indicate an absent BMC. */
static int probe_bmc(void)
{
	static const uint8_t request[] = { SSIF_REQUEST, 2, IPMI_APP_REQUEST,
					   IPMI_GET_DEVICE_ID };
	uint8_t data[SG2044_SMBUS_BLOCK_MAX];
	int ret;

	for (int i = 0; i < 3; i++) {
		if (i)
			mdelay(30);
		ret = sg2044_smbus_write(0, BMC_SSIF_ADDR, request, sizeof(request));
		if (ret != SG2044_SMBUS_ADDR_NACK)
			break;
	}
	if (ret < 0)
		return ret;

	for (int i = 0; i < 10; i++) {
		mdelay(30);
		ret = sg2044_smbus_read_block(0, BMC_SSIF_ADDR, SSIF_RESPONSE, data);
		if (ret != SG2044_SMBUS_ADDR_NACK)
			break;
	}
	if (ret >= 14 && data[0] == IPMI_APP_RESPONSE &&
	    data[1] == IPMI_GET_DEVICE_ID && data[2] == 0)
		return 0;
	return SG2044_SMBUS_ERROR;
}

static void identify_board(void *unused)
{
	uint32_t id = read32((void *)SG2044_FSBL_BOARD_ID);

	if (id != SRD3_BOARD_ID)
		die("Unsupported SG2044 board ID %#x", id);

	int bmc = probe_bmc();

	if (!bmc) {
		board_model = SRD3_12;
	} else if (bmc == SG2044_SMBUS_ADDR_NACK) {
		uint8_t type;
		int ret = sg2044_smbus_read_byte(1, MCU_ADDR, MCU_BOARD_TYPE, &type);

		if (ret != 1)
			die("SG2044 board detection: bmc=%d, MCU type read failed (%d)",
			    bmc, ret);
		if (type != MCU_TYPE_BM1690_EVB)
			die("SG2044 board detection: bmc=%d, unexpected MCU type=%#x",
			    bmc, type);
		board_model = SRD3_10;
	} else {
		die("SG2044 board detection: BMC probe failed (bmc=%d)", bmc);
	}

	printk(BIOS_INFO, "SG2044 board %#x: SRD3-%u\n", id, board_model);
}
BOOT_STATE_INIT_ENTRY(BS_PRE_DEVICE, BS_ON_ENTRY, identify_board, NULL);

static void load_board_fdt(void *unused)
{
	const char *name = board_model == SRD3_12 ?
		"sg2044-sophgo-srd3-12.dtb" : "sg2044-sophgo-srd3-10.dtb";
	void *fdt = cbfs_map(name, NULL);

	if (!fdt || !fdt_is_valid(fdt))
		die("Invalid or missing %s", name);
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
	static const struct sg2044_pcie_slot srd3_12[] = {
		{ 0, 0, 6, 3, 0, 8 }, { 0, 1, 2, 1, 0, 8 }, { 1, 0, 20, 5, 0, 4 },
		{ 1, 0, 21, 2, 1, 4 }, { 1, 1, 22, 4, 0, 8 }, { 2, 0, 7, 0, 0, 8 },
	};
	if (board_model == SRD3_12)
		sg2044_pcie_init(srd3_12, ARRAY_SIZE(srd3_12));
	else
		sg2044_pcie_init(srd3_10, ARRAY_SIZE(srd3_10));
}
BOOT_STATE_INIT_ENTRY(BS_DEV_INIT, BS_ON_ENTRY, init_pcie_slots, NULL);
