/* SPDX-License-Identifier: GPL-2.0-only */

#include <memlayout.h>
#include <arch/header.ld>
#include <soc/addressmap.h>

SECTIONS
{
	DRAM_START(0)
	OPENSBI(CONFIG_OPENSBI_TEXT_START, 2M)
	/* The S-mode payload starts at 2 MiB. */
	RAMSTAGE(0x04000000, 2M)
	STACK(0x04200000, 4K)
	PRERAM_CBMEM_CONSOLE(0x04201000, 16K)
	FMAP_CACHE(0x04205000, 4K)
	CBFS_MCACHE(0x04206000, 16K)

	/* The SRAM loader starts execution after the BootROM area. */
	BOOTBLOCK(K1_ROM_BASE + 384K, 128K)
}
