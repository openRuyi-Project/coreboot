/* SPDX-License-Identifier: GPL-2.0-only */

#ifndef SOC_SOPHGO_SG2044_SMBUS_H
#define SOC_SOPHGO_SG2044_SMBUS_H

#include <types.h>

enum {
	SG2044_SMBUS_ERROR = -1,
	SG2044_SMBUS_ADDR_NACK = -2,
	SG2044_SMBUS_BLOCK_MAX = 32,
};

/* Return the number of bytes transferred or a negative error. */
int sg2044_smbus_write(unsigned int bus, uint8_t addr, const uint8_t *data, size_t len);
int sg2044_smbus_read_byte(unsigned int bus, uint8_t addr, uint8_t cmd, uint8_t *data);
int sg2044_smbus_read_block(unsigned int bus, uint8_t addr, uint8_t cmd,
			    uint8_t data[SG2044_SMBUS_BLOCK_MAX]);

#endif
