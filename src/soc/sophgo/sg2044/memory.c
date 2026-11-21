// SPDX-License-Identifier: GPL-2.0-only
#include <cbmem.h>
#include <commonlib/helpers.h>
#include <console/console.h>
#include <device/mmio.h>
#include <soc/addressmap.h>
#include <soc/memory.h>
#include <timer.h>

#define EFUSE_MODE      0x00
#define EFUSE_ADDRESS   0x04
#define EFUSE_READ_DATA 0x0c
#define EFUSE_READ      2

static uint32_t read_cell(unsigned int cell)
{
	void *mode = (void *)(SG2044_EFUSE1 + EFUSE_MODE);

	write32(mode, 0);
	if (!wait_us(10000, !(read32(mode) & 3)))
		die("SG2044 eFuse controller busy");
	write32((void *)(SG2044_EFUSE1 + EFUSE_ADDRESS), cell);
	write32(mode, EFUSE_READ);
	if (!wait_us(10000, !(read32(mode) & 3)))
		die("SG2044 eFuse read timed out");
	return read32((void *)(SG2044_EFUSE1 + EFUSE_READ_DATA));
}

uint64_t sg2044_dram_size(void)
{
	/*
	 * SOPHGO stores redundant copies of each geometry word. On early
	 * chips the geometry cells hold the serial number instead.
	 */
	uint32_t misc = read_cell(94) | read_cell(95);

	if (misc & BIT(14))
		return 128ULL * GiB;

	uint32_t info = read_cell(88) | read_cell(89);
	unsigned int valid = (info >> 12) & 3;
	unsigned int capacity = (info >> 2) & 3;
	unsigned int channels = (info >> 6) & 3;

	/* The SRD3 reference ZSBL uses eight 16 GiB packages by default. */
	if (valid == 0 || valid == 3)
		return 128ULL * GiB;
	if (capacity > 1 || channels > 1)
		die("Unsupported SG2044 DRAM geometry");
	return ((16ULL * GiB) >> capacity) * (8 >> channels);
}

uintptr_t cbmem_top_chipset(void)
{
	/* Keep CBMEM below 4 GiB on all supported DRAM configurations. */
	return MIN(SG2044_DRAM_BASE + sg2044_dram_size(), 4ULL * GiB);
}
