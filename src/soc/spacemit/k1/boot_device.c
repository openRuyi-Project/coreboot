// SPDX-License-Identifier: GPL-2.0-only

#include <boot_device.h>
#include <bootmem.h>
#include <soc/addressmap.h>

static const struct mem_region_device boot_dev =
	MEM_REGION_DEV_RO_INIT(K1_ROM_BASE, CONFIG_ROM_SIZE);

const struct region_device *boot_device_ro(void)
{
	return &boot_dev.rdev;
}

void bootmem_platform_add_ranges(void)
{
	/* Keep the source image intact until the last CBFS load. */
	bootmem_add_range(K1_ROM_BASE, CONFIG_ROM_SIZE, BM_MEM_RAMSTAGE);
}
