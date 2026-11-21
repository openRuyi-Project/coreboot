/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef SOC_SOPHGO_SG2044_PCIE_H
#define SOC_SOPHGO_SG2044_PCIE_H

#include <stddef.h>
#include <stdint.h>

struct sg2044_pcie_slot {
	uint8_t c2c;
	uint8_t wrapper;
	uint8_t perst_gpio;
	uint8_t slot;
};

/* Initialize the CPU-mode x8 root ports wired on this board. */
void sg2044_pcie_init_x8(const struct sg2044_pcie_slot *slots, size_t count);

#endif
