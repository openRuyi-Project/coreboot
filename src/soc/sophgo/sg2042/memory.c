// SPDX-License-Identifier: GPL-2.0-only
#include <cbmem.h>
#include <commonlib/helpers.h>
#include <console/console.h>
#include <device/mmio.h>
#include <soc/addressmap.h>
#include <soc/memory.h>
#include <symbols.h>

static uint64_t peer_dram_base(void)
{
	uint32_t layout = read32((void *)SG2042_DDR_LAYOUT);

	if (read32((void *)SG2042_BOARD_TYPE) != SG2042_BOARD_PISCES ||
	    (layout != SG2042_LAYOUT_COMPACT && layout != SG2042_LAYOUT_NATIVE))
		die("Unsupported SG2042 dual-socket handoff");
	if (read32((void *)(SG2042_SOCKET_STRIDE + SG2042_DDR_LAYOUT)) != layout)
		die("SG2042 sockets disagree on DDR layout");

	return layout == SG2042_LAYOUT_COMPACT ? SG2042_COMPACT_SOCKET_SIZE : SG2042_SOCKET_STRIDE;
}

unsigned int sg2042_memory_map(struct sg2042_range ranges[SG2042_MAX_RANGES])
{
	unsigned int sockets = sg2042_socket_count();
	uint64_t peer_base = sockets == 2 ? peer_dram_base() : 0;
	unsigned int n = 0;

	for (unsigned int socket = 0; socket < sockets; socket++) {
		/* The size field encodes 40 - log2(bytes). 41 means empty. */
		uintptr_t sys_offset = socket * SG2042_SOCKET_STRIDE;
		uint32_t geometry = read32((void *)(sys_offset + SG2042_DDR_SIZE));
		uint64_t base = socket * peer_base;

		for (unsigned int i = 0; i < SG2042_CHANNELS_PER_SOCKET; i++, geometry >>= 8) {
			unsigned int code = geometry & 0xff;

			if (peer_base == SG2042_COMPACT_SOCKET_SIZE && code != 6)
				die("Invalid compact SG2042 DDR geometry");
			if (code == 41)
				continue;
			if (code < (sockets == 2 ? 2 : 4) || code > 40)
				die("Invalid SG2042 DDR geometry");
			uint64_t size = 1ULL << (40 - code);
			uint64_t end = base + size;
			if (sockets == 2 && ((base & (size - 1)) ||
			    end - socket * peer_base > SG2042_SOCKET_STRIDE / 2))
				die("Invalid SG2042 channel window");
			unsigned int node = socket * SG2042_CHANNELS_PER_SOCKET + i;
			/* Only socket 0 has the reserved 3 to 4 GiB PCIe aperture. */
			if (base < SG2042_PCIE_BASE)
				ranges[n++] = (struct sg2042_range){base,
					MIN(end, SG2042_PCIE_BASE) - base, node};
			if (end > SG2042_PCIE_END) {
				uint64_t start = MAX(base, SG2042_PCIE_END);

				ranges[n++] = (struct sg2042_range){start, end - start, node};
			}
			base = end;
		}
	}
	if (!n || ranges[0].base || ranges[0].size < (uintptr_t)_epreram_cbfs_cache + 2 * MiB)
		die("Insufficient SG2042 low memory");
	return n;
}

uintptr_t cbmem_top_chipset(void)
{
	struct sg2042_range ranges[SG2042_MAX_RANGES];
	sg2042_memory_map(ranges);
	return ranges[0].base + ranges[0].size;
}
