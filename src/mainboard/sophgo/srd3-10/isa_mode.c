// SPDX-License-Identifier: GPL-2.0-only
#include <bootstate.h>
#include <commonlib/device_tree.h>
#include <commonlib/region.h>
#include <console/console.h>
#include <device/mmio.h>
#include <drivers/efi/efivars.h>
#include <program_loading.h>
#include <string.h>

#define SPI0_BASE		0x7001000000ULL
#define SPI0_CLOCK		((void *)0x7050002004ULL)
#define SPI0_GATE		(1U << 5)
#define SPIFMC_DMMR		((void *)(SPI0_BASE + 0x0c))
#define SPIFMC_TRAN_CSR		((void *)(SPI0_BASE + 0x10))
#define SPIFMC_DMMR_READ	((1U << 21) | (1U << 20) | (3U << 12) | (1U << 11) | (4U << 8) | 1U)
#define TABLE_OFFSET		0x80000U
#define FLASH_BYTES		(64 * MiB)
#define STORE_OFFSET		0xe00000U
#define STORE_BYTES		(576 * KiB)
#define MODE_EMULATE		1
#define MODE_REPORT		2
#define SCP_MAGIC		0x55aa55aa

struct flash_partition {
	uint32_t magic;
	char name[32];
	uint32_t offset, size, reserved;
	uint64_t load_address;
};
_Static_assert(sizeof(struct flash_partition) == 56, "FSBL partition entry size");

static uint8_t boot_mode = MODE_EMULATE;

static uint32_t variable_store(void)
{
	const struct flash_partition *table = (const void *)(SPI0_BASE + TABLE_OFFSET);
	uint32_t start = 0;
	unsigned int i, index = 0;
	for (i = 0; i < 4 * KiB / sizeof(*table); i++) {
		const struct flash_partition *p = &table[i];
		if (p->magic != SCP_MAGIC)
			break;
		if (!p->size || p->offset >= FLASH_BYTES || p->size > FLASH_BYTES - p->offset)
			return 0;
		if (memcmp(p->name, "ruyi-vars", sizeof("ruyi-vars")))
			continue;
		if (start || p->offset != STORE_OFFSET || p->size != STORE_BYTES)
			return 0;
		index = i;
		start = p->offset;
	}
	if (!start || i == 4 * KiB / sizeof(*table))
		return 0;
	for (unsigned int j = 0; j < i; j++) {
		if (j != index && table[j].offset < start + STORE_BYTES &&
		    table[j].offset + table[j].size > start)
			return 0;
	}
	return start;
}

static uint8_t read_mode(void)
{
	static const EFI_GUID guid = {0xf7b4a0b4, 0x9eba, 0x47c9,
		{0xbf, 0x69, 0x21, 0x06, 0xdb, 0xc8, 0xe6, 0xc4}};
	uint32_t clock = read32(SPI0_CLOCK);
	setbits32(SPI0_CLOCK, SPI0_GATE);
	write32(SPIFMC_DMMR, 0);
	uint32_t saved = read32(SPIFMC_TRAN_CSR);
	write32(SPIFMC_TRAN_CSR, SPIFMC_DMMR_READ);
	write32(SPIFMC_DMMR, 1);
	uint8_t mode = MODE_EMULATE;
	uint32_t size = sizeof(mode), start = variable_store();
	if (start) {
		struct region_device volume;
		if (rdev_chain_mem(&volume, (const void *)(SPI0_BASE + start), STORE_BYTES) ||
		    efi_fv_get_option(&volume, &guid, "Rva23U64Mode", &mode, &size) != CB_SUCCESS ||
		    size != sizeof(mode) || mode > MODE_REPORT)
			mode = MODE_EMULATE;
	}
	write32(SPIFMC_DMMR, 0);
	write32(SPIFMC_TRAN_CSR, saved);
	if (!(clock & SPI0_GATE))
		clrbits32(SPI0_CLOCK, SPI0_GATE);
	return mode;
}

static int mode_handoff(struct device_tree_fixup *unused, struct device_tree *tree)
{
	if (!CONFIG(SOPHGO_SD_RECOVERY) && boot_mode != MODE_REPORT)
		return 0;
	struct device_tree_node *chosen = dt_find_node_by_path(tree, "/chosen", NULL, NULL, 1);
	if (!chosen)
		return -1;
	if (CONFIG(SOPHGO_SD_RECOVERY))
		dt_add_u32_prop(chosen, "ruyi,sd-recovery", 1);
	else
		dt_add_u32_prop(chosen, "ruyi,rva23u64-mode", boot_mode);
	return 0;
}

static void select_mode(void *unused)
{
	static struct device_tree_fixup fixup = { .fixup = mode_handoff };
	boot_mode = CONFIG(SOPHGO_SD_RECOVERY) ? MODE_EMULATE : read_mode();
	printk(BIOS_INFO, "SG2044 RVA23U64 mode %u\n", boot_mode);
	list_insert_after(&fixup.list_node, &device_tree_fixups);
}
BOOT_STATE_INIT_ENTRY(BS_WRITE_TABLES, BS_ON_ENTRY, select_mode, NULL);

int prog_locate_hook(struct prog *prog)
{
	if (prog_type(prog) == PROG_OPENSBI && boot_mode)
		prog->name = CONFIG_CBFS_PREFIX "/opensbi-rva23";
	return 0;
}
