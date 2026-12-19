// SPDX-License-Identifier: GPL-2.0-only

#include <arch/encoding.h>
#include <device/mmio.h>
#include <mcall.h>
#include <soc/addressmap.h>
#include <timer.h>

#define K1_TIMEBASE_MHZ	24

void timer_monotonic_get(struct mono_time *mt)
{
	mono_time_set_usecs(mt, rdtime() / K1_TIMEBASE_MHZ);
}

void mtime_init(void)
{
	HLS()->time = (uint64_t *)(K1_CLINT_BASE + 0xbff8);
	HLS()->timecmp = (uint64_t *)(K1_CLINT_BASE + 0x4000 + 8 * read_csr(mhartid));
}

void set_msip(int hart, int value)
{
	if (hart >= 0 && hart < CONFIG_MAX_CPUS)
		write32((void *)(K1_CLINT_BASE + 4 * (uintptr_t)hart), !!value);
}
