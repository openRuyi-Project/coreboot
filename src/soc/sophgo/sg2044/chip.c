// SPDX-License-Identifier: GPL-2.0-only
#include <bootstate.h>
#include <cbmem.h>
#include <commonlib/device_tree.h>
#include <device/device.h>
#include <soc/addressmap.h>
#include <soc/memory.h>

static void read_resources(struct device *dev)
{
	ram_from_to(dev, 0, SG2044_DRAM_BASE, SG2044_DRAM_BASE + sg2044_dram_size());
}

static int fixup_memory(struct device_tree_fixup *fixup, struct device_tree *tree)
{
	uint64_t start = SG2044_DRAM_BASE, size = sg2044_dram_size();
	void *cbmem;
	size_t bytes;
	struct device_tree_node *memory = dt_find_node_by_path(tree, "/memory@80000000",
							       NULL, NULL, 0);
	if (!memory || cbmem_get_region(&cbmem, &bytes))
		return -1;
	dt_add_reg_prop(memory, &start, &size, 1, 2, 2);
	return dt_add_reserved_memory_region(tree, "coreboot", NULL, (uintptr_t)cbmem,
					     bytes, true) ? 0 : -1;
}

static struct device_tree_fixup memory_fixup = { .fixup = fixup_memory };
static struct device_operations cpu_ops = {
	.read_resources = read_resources,
	.set_resources = noop_set_resources,
};

static void enable_dev(struct device *dev)
{
	if (dev->path.type == DEVICE_PATH_CPU_CLUSTER)
		dev->ops = &cpu_ops;
}

struct chip_operations soc_sophgo_sg2044_ops = {
	.name = "SOPHGO SG2044",
	.enable_dev = enable_dev,
};

static void register_memory_fixup(void *unused)
{
	list_insert_after(&memory_fixup.list_node, &device_tree_fixups);
}
BOOT_STATE_INIT_ENTRY(BS_WRITE_TABLES, BS_ON_EXIT, register_memory_fixup, NULL);
