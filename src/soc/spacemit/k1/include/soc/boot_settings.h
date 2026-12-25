// SPDX-License-Identifier: GPL-2.0-only
#ifndef SOC_SPACEMIT_K1_BOOT_SETTINGS_H
#define SOC_SPACEMIT_K1_BOOT_SETTINGS_H

#include <stdint.h>

#define K1_SETTINGS_OFFSET 0x5d000U
#define K1_SETTINGS_MAGIC 0x313030474643314bULL /* K1CFG001 */

#define K1_SETTINGS_STRIDE 0x1000U
#define K1_RECORD_MAGIC 0x313030544553314bULL /* K1SET001 */
#define K1_DEFAULTS_MASK 7U
#define K1_MODE_EMULATE 1U
#define K1_MODE_REPORT 2U

/* K1RUYI01 media numbers, also passed to the payload in /chosen. */
enum k1_boot_media {
	K1_BOOT_SD = 0,
	K1_BOOT_EMMC = 1,
	K1_BOOT_SPI = 2,
};

struct settings_record {
	uint64_t magic;
	uint32_t generation;
	uint32_t defaults;
	uint32_t mode;
	uint32_t crc;
};

struct k1_boot_settings {
	uint64_t magic;
	uint32_t defaults;
	uint32_t mode;
	uint32_t media;
};

enum k1_boot_media k1_boot_media(void);

#endif
