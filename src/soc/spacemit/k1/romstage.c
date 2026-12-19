// SPDX-License-Identifier: GPL-2.0-only

#include <cbmem.h>
#include <program_loading.h>
#include <romstage_common.h>
#include <soc/addressmap.h>

uintptr_t cbmem_top_chipset(void)
{
	return K1_ROM_BASE;
}

void __noreturn romstage_main(void)
{
	cbmem_initialize_empty();
	run_ramstage();
}
