/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef SOC_SOPHGO_SG2042_MEMORY_H
#define SOC_SOPHGO_SG2042_MEMORY_H
#include <types.h>

#define SG2042_HARTS_PER_SOCKET 64
#define SG2042_CLUSTERS_PER_SOCKET 16
#define SG2042_CHANNELS_PER_SOCKET 4
/* Four DDR channels per socket, with one split for the low PCIe aperture. */
#define SG2042_MAX_RANGES (2 * SG2042_CHANNELS_PER_SOCKET + 1)
struct sg2042_range {
	uint64_t base;
	uint64_t size;
	unsigned int node;
};
unsigned int sg2042_memory_map(struct sg2042_range ranges[SG2042_MAX_RANGES]);
unsigned int sg2042_socket_count(void);
#endif
