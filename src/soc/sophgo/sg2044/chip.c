// SPDX-License-Identifier: GPL-2.0-only
#include <bootstate.h>
#include <cbmem.h>
#include <commonlib/device_tree.h>
#include <device/device.h>
#include <endian.h>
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

	/*
	 * Linux resets the inbound iATUs during probe and rebuilds them from
	 * dma-ranges. Describe the CPU-mode identity mapping at its detected size.
	 * dt_add_bin_prop retains its data pointer until the tree is flattened.
	 */
	static uint32_t dma_range[7];
	struct device_tree_node *soc = dt_find_node_by_path(tree, "/soc", NULL, NULL, 0);
	struct device_tree_node *port = NULL;

	if (!soc)
		return -1;
	dma_range[0] = htobe32(0x03000000); /* PCI 64-bit memory */
	dma_range[1] = dma_range[3] = htobe32(start >> 32);
	dma_range[2] = dma_range[4] = htobe32((uint32_t)start);
	dma_range[5] = htobe32(size >> 32);
	dma_range[6] = htobe32((uint32_t)size);
	while ((port = dt_find_next_compat_child(soc, port, "sophgo,sg2044-pcie")))
		dt_add_bin_prop(port, "dma-ranges", dma_range, sizeof(dma_range));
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
