// SPDX-License-Identifier: GPL-2.0-only

#include <bootstate.h>
#include <cbmem.h>
#include <commonlib/device_tree.h>
#include <console/console.h>
#include <device/device.h>
#include <device/mmio.h>
#include <program_loading.h>
#include <soc/addressmap.h>
#include <soc/boot_settings.h>

#define K1_DDR_CS_MAP(cs)	(K1_DDR_BASE + 0x200 + 8 * (uintptr_t)(cs))
#define K1_LOW_RAM_LIMIT	(2ULL * GiB)
#define K1_HIGH_RAM_BASE	(4ULL * GiB)

DEFINE_BIT(DDR_CS_ENABLED, 0)
DEFINE_BITFIELD(DDR_CS_SIZE, 20, 16)

static const struct k1_boot_settings *const settings =
	(const void *)(K1_ROM_BASE + K1_SETTINGS_OFFSET);

enum k1_boot_media k1_boot_media(void)
{
	return settings->media;
}

int prog_locate_hook(struct prog *prog)
{
	/* The SRAM loader also selects the mode for read-only SD recovery. */
	if (prog_type(prog) == PROG_OPENSBI && settings->mode > 0 &&
	    settings->mode <= K1_MODE_REPORT)
		prog->name = CONFIG_CBFS_PREFIX "/opensbi-rva23";
	return 0;
}

static uint64_t low_ram_size;
static uint64_t high_ram_size;

static uint64_t cs_size(unsigned int cs)
{
	uint32_t map = read32((void *)K1_DDR_CS_MAP(cs));
	unsigned int size = EXTRACT_BITFIELD(map, DDR_CS_SIZE);

	if (!EXTRACT_BITFIELD(map, DDR_CS_ENABLED))
		return 0;

	/* K1 encodes 512 MiB through 8 GiB as successive powers of two. */
	if (size < 0xd || size > 0x11)
		die("K1 DDR CS%u has invalid map %#x\n", cs, map);
	return (512ULL * MiB) << (size - 0xd);
}

static void read_resources(struct device *dev)
{
	uint64_t total = cs_size(0) + cs_size(1);

	if (total < K1_ROM_BASE + CONFIG_ROM_SIZE)
		die("K1 DDR map does not cover the boot image\n");

	/* The 2 to 4 GiB peripheral window splits DRAM into two banks. */
	low_ram_size = MIN(total, K1_LOW_RAM_LIMIT);
	high_ram_size = total - low_ram_size;
	ram_range(dev, 0, 0, low_ram_size);
	if (high_ram_size)
		ram_range(dev, 1, K1_HIGH_RAM_BASE, high_ram_size);
}

static int set_memory_node(struct device_tree *tree, const char *path, u64 base, u64 size)
{
	struct device_tree_node *node = dt_find_node_by_path(tree, path, NULL, NULL, 1);

	if (!node)
		return -1;
	dt_add_string_prop(node, "device_type", "memory");
	dt_add_reg_prop(node, &base, &size, 1, 2, 2);
	return 0;
}

static int fixup_memory(struct device_tree_fixup *fixup, struct device_tree *tree)
{
	struct device_tree_node *chosen = dt_find_node_by_path(tree, "/chosen", NULL, NULL, 1);
	void *cbmem;
	size_t bytes;

	if (!chosen)
		return -1;
	dt_add_u32_prop(chosen, "ruyi,k1-boot-media", k1_boot_media());
	if (settings->magic == K1_SETTINGS_MAGIC) {
		dt_add_u32_prop(chosen, "ruyi,k1-settings", settings->defaults);
		dt_add_u32_prop(chosen, "ruyi,rva23u64-mode", settings->mode);
	}

	/* The payload expects one address/size pair per memory node. */
	if (high_ram_size && set_memory_node(tree, "/memory@100000000", K1_HIGH_RAM_BASE,
					     high_ram_size))
		return -1;
	if (!low_ram_size || set_memory_node(tree, "/memory@0", 0, low_ram_size))
		return -1;
	if (cbmem_get_region(&cbmem, &bytes))
		return -1;
	return dt_add_reserved_memory_region(tree, "coreboot", NULL, (uintptr_t)cbmem,
					     bytes, true) ? 0 : -1;
}

static struct device_tree_fixup memory_fixup = { .fixup = fixup_memory };

static void register_memory_fixup(void *unused)
{
	list_insert_after(&memory_fixup.list_node, &device_tree_fixups);
}

BOOT_STATE_INIT_ENTRY(BS_WRITE_TABLES, BS_ON_EXIT, register_memory_fixup, NULL);

struct device_operations spacemit_k1_cpu_ops = {
	.read_resources = read_resources,
	.set_resources = noop_set_resources,
};

struct chip_operations soc_spacemit_k1_ops = {
	.name = "SpacemiT K1",
};
