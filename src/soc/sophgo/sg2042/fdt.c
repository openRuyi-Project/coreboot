// SPDX-License-Identifier: GPL-2.0-only
#include <arch/smp/smp.h>
#include <bootstate.h>
#include <cbmem.h>
#include <commonlib/device_tree.h>
#include <soc/memory.h>
#include <stdio.h>
#include <string.h>

static int fixup(struct device_tree_fixup *unused, struct device_tree *tree)
{
	struct sg2042_range ranges[SG2042_MAX_RANGES];
	unsigned int count = sg2042_memory_map(ranges);
	unsigned int harts = smp_get_hart_count();
	struct device_tree_node *node;
	void *cbmem_base;
	size_t cbmem_size;

	if (CONFIG(SOPHGO_SD_RECOVERY)) {
		node = dt_find_node_by_path(tree, "/chosen", NULL, NULL, 1);
		if (!node)
			return -1;
		dt_add_u32_prop(node, "ruyi,sd-recovery", 1);
	}

	/* Rebuild the memory nodes from the active channel map. */
	list_for_each(node, tree->root->children, list_node) {
		const char *type = dt_find_string_prop(node, "device_type");

		if (type && !strcmp(type, "memory"))
			list_remove(&node->list_node);
	}

	for (unsigned int i = 0; i < count; i++) {
		char path[40];
		snprintf(path, sizeof(path), "/memory@%llx", (unsigned long long)ranges[i].base);
		node = dt_find_node_by_path(tree, path, NULL, NULL, 1);
		if (!node)
			return -1;
		dt_add_string_prop(node, "device_type", "memory");
		dt_add_reg_prop(node, &ranges[i].base, &ranges[i].size, 1, 2, 2);
		dt_add_u32_prop(node, "numa-node-id", ranges[i].node);
	}
	for (unsigned int i = 0; i < harts; i++) {
		char path[32];

		if (smp_hart_is_present(i))
			continue;
		snprintf(path, sizeof(path), "/cpus/cpu@%x", i);
		node = dt_find_node_by_path(tree, path, NULL, NULL, 0);
		if (!node)
			return -1;
		dt_add_string_prop(node, "status", "disabled");
	}
	if (cbmem_get_region(&cbmem_base, &cbmem_size) ||
	    !dt_add_reserved_memory_region(tree, "coreboot", NULL, (uintptr_t)cbmem_base,
					   cbmem_size, true))
		return -1;
	return 0;
}

static struct device_tree_fixup memory_fixup = { .fixup = fixup };

static void register_fixup(void *unused)
{
	list_insert_after(&memory_fixup.list_node, &device_tree_fixups);
}
BOOT_STATE_INIT_ENTRY(BS_WRITE_TABLES, BS_ON_EXIT, register_fixup, NULL);
