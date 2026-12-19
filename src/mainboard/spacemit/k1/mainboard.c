// SPDX-License-Identifier: GPL-2.0-only

#include <bootstate.h>
#include <cbfs.h>
#include <commonlib/device_tree.h>
#include <commonlib/endian.h>
#include <console/console.h>
#include <device/device.h>
#include <mcall.h>

#define BPI_F3_DTB "k1-bananapi-f3.dtb"

static void prepare_fdt(void *unused)
{
	const char *name = BPI_F3_DTB;
	struct fdt_header *fdt;
	size_t size;

	fdt = cbfs_map(name, &size);
	if (!fdt || size < sizeof(*fdt) || read_be32(&fdt->totalsize) != size ||
	    !fdt_is_valid(fdt))
		die("K1: Invalid device tree %s in CBFS\n", name);

	printk(BIOS_INFO, "K1: Using %s\n", name);
	HLS()->fdt = fdt;
}

BOOT_STATE_INIT_ENTRY(BS_WRITE_TABLES, BS_ON_EXIT, prepare_fdt, NULL);

struct chip_operations mainboard_ops = {
	.name = "SpacemiT K1",
};
