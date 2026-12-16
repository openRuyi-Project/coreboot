/* SPDX-License-Identifier: GPL-2.0-only */
#include <memlayout.h>
#include <arch/header.ld>
#include <soc/addressmap.h>

SECTIONS
{
	DRAM_START(0)
	/*
	 * OpenSBI's RW data, hart stacks and heap must also fit its naturally
	 * aligned PMP region when all 128 harts are present.
	 */
	OPENSBI(CONFIG_OPENSBI_TEXT_START, 4M)
	RAMSTAGE(0x01000000, 2M)
	MEM_STACK(0x01200000, CONFIG_MAX_CPUS * 4K)
	POSTRAM_CBFS_CACHE(_emem_stack, 2M)

	/* Both sockets enter at the first byte of the primary socket's zsbl.bin. */
	BOOTBLOCK(SG2042_ZSBL_BASE, 128K)
	CAR_STACK(SG2042_ZSBL_BASE + CONFIG_ROM_SIZE, CONFIG_MAX_CPUS * 4K)
	PRERAM_CBMEM_CONSOLE(_ecar_stack, 8K)
	CBFS_MCACHE(_epreram_cbmem_console, 8K)
	FMAP_CACHE(_ecbfs_mcache, 4K)
	PRERAM_CBFS_CACHE(_efmap_cache, 128K)
}
