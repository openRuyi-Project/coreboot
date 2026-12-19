// SPDX-License-Identifier: GPL-2.0-only
/*
 * EEPROM wiring follows SpacemiT's k1x-i2c-eeprom.c. TWSI timing follows
 * Linux i2c-k1.c (Copyright 2024-2025 Troy Mitchell).
 */

#include <bootstate.h>
#include <cbfs.h>
#include <commonlib/device_tree.h>
#include <commonlib/endian.h>
#include <console/console.h>
#include <delay.h>
#include <device/device.h>
#include <device/mmio.h>
#include <mcall.h>
#include <string.h>
#include <timer.h>

#define TWSI2_CLOCK		((void *)0xd4015038)
#define BUS_CLOCK		BIT(0)
#define FUNC_CLOCK		BIT(1)
#define TWSI_RESET		BIT(2)
#define CLOCK_MUX		(7U << 4)
#define TWSI2_SCL		((void *)0xd401e154)
#define TWSI2_SDA		((void *)0xd401e158)
#define PAD_MUX			7U
#define PAD_TWSI2		4U
#define TWSI2_REG(off)		((void *)(0xd4012000UL + (off)))
#define ICR			TWSI2_REG(0x00)
#define START			BIT(0)
#define STOP			BIT(1)
#define NACK			BIT(2)
#define TRANSFER		BIT(3)
#define UNIT_RESET		BIT(10)
#define MASTER			(BIT(13) | BIT(14) | BIT(21) | BIT(26))
#define ISR			TWSI2_REG(0x04)
#define NO_ACK			BIT(14)
#define BUSY			(BIT(15) | BIT(16) | BIT(17))
#define TX_EMPTY		BIT(19)
#define RX_FULL			BIT(20)
#define STOP_DETECTED		BIT(26)
#define ERRORS			(BIT(18) | BIT(22) | BIT(31))
#define EVENTS			(TX_EMPTY | RX_FULL | STOP_DETECTED | ERRORS)
#define IDBR			TWSI2_REG(0x0c)
#define ILCR			TWSI2_REG(0x10)
#define IWCR			TWSI2_REG(0x14)
#define IRCR			TWSI2_REG(0x18)
#define BYPASS_SDA_GLITCH_FIX	BIT(7)
#define IBMR			TWSI2_REG(0x1c)
#define LINES_HIGH		(BIT(0) | BIT(1))
#define EEPROM_ADDR		0x50
#define EEPROM_SIZE		256
#define TLV_HEADER_SIZE		11
#define TLV_PRODUCT		0x21
#define TLV_BASE_MAC		0x24
#define TLV_MAC_COUNT		0x2a
#define TLV_CRC32		0xfe
#define ETH_PORTS		2
#define MAC_LEN			6

static int transfer_byte(uint32_t flags, uint8_t tx, uint8_t *rx)
{
	uint32_t ready = rx ? RX_FULL : TX_EMPTY;
	uint32_t status;

	write32(ISR, EVENTS);
	if (!rx)
		write32(IDBR, tx);
	write32(ICR, MASTER | TRANSFER | flags);
	if (!wait_us(1000, ((status = read32(ISR)) & ERRORS) ||
			   ((status & ready) && !(read32(ICR) & TRANSFER))))
		return -1;
	if ((status & ERRORS) || (!rx && (status & NO_ACK)))
		return -1;
	if (rx)
		*rx = read32(IDBR);
	return 0;
}

static int read_eeprom(uint8_t data[EEPROM_SIZE])
{
	const uint32_t clock = read32(TWSI2_CLOCK);
	const uint32_t scl = read32(TWSI2_SCL);
	const uint32_t sda = read32(TWSI2_SDA);
	uint32_t enable = (clock & ~(CLOCK_MUX | TWSI_RESET)) | BUS_CLOCK | FUNC_CLOCK;
	int ret = -1;

	/* The SRAM loader enables the pin controller and the PLL1 / 78 output. */
	clrsetbits32(TWSI2_SCL, PAD_MUX, PAD_TWSI2);
	clrsetbits32(TWSI2_SDA, PAD_MUX, PAD_TWSI2);
	write32(TWSI2_CLOCK, enable | TWSI_RESET);
	udelay(2);
	write32(TWSI2_CLOCK, enable);
	if ((read32(TWSI2_CLOCK) & (CLOCK_MUX | TWSI_RESET | BUS_CLOCK | FUNC_CLOCK)) !=
	    (BUS_CLOCK | FUNC_CLOCK))
		goto restore;

	write32(ICR, UNIT_RESET);
	udelay(10);
	write32(ICR, 0);
	setbits32(IRCR, BYPASS_SDA_GLITCH_FIX);
	/* Standard mode, SCL = (2457.6 MHz / 78) / (2 * 154 + 8). */
	write32(IWCR, 10 | (1 << 5) | (5 << 10));
	clrsetbits32(ILCR, 0x1ff, 154);
	write32(ICR, MASTER);

	/* Set the byte pointer and issue a repeated START without a data write. */
	if (!wait_us(1000, !(read32(ISR) & BUSY) && (read32(IBMR) & LINES_HIGH) == LINES_HIGH) ||
	    transfer_byte(START, EEPROM_ADDR << 1, NULL) ||
	    transfer_byte(0, 0, NULL) ||
	    transfer_byte(START, (EEPROM_ADDR << 1) | 1, NULL))
		goto reset;

	for (size_t i = 0; i < EEPROM_SIZE; i++) {
		uint32_t flags = i + 1 == EEPROM_SIZE ? NACK | STOP : 0;

		if (transfer_byte(flags, 0, &data[i]))
			goto reset;
	}
	if (wait_us(1000, (read32(ISR) & (STOP_DETECTED | BUSY | ERRORS)) == STOP_DETECTED))
		ret = 0;
reset:
	write32(ICR, UNIT_RESET);
	udelay(10);
	write32(ICR, 0);
restore:
	write32(TWSI2_CLOCK, clock);
	write32(TWSI2_SCL, scl);
	write32(TWSI2_SDA, sda);
	return ret;
}

static bool valid_mac(const uint8_t *mac, size_t len)
{
	static const uint8_t zero[MAC_LEN];

	return mac && len == MAC_LEN && !(mac[0] & 1) && memcmp(mac, zero, MAC_LEN);
}

static uint32_t onie_crc32(const uint8_t *data, size_t len)
{
	uint32_t crc = UINT32_MAX;

	while (len--) {
		crc ^= *data++;
		for (unsigned int i = 0; i < 8; i++)
			crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320U : 0);
	}
	return ~crc;
}

struct board_info {
	const uint8_t *product;
	size_t product_len;
	const uint8_t *base_mac;
	unsigned int mac_count;
};

/* The FDT keeps property values by reference until it is flattened. */
static uint8_t mac[ETH_PORTS][MAC_LEN];

static bool parse_eeprom(const uint8_t data[EEPROM_SIZE], struct board_info *info)
{
	size_t end = TLV_HEADER_SIZE + read_be16(data + 9);
	bool seen_base = false, seen_count = false;

	if (memcmp(data, "TlvInfo", 8) || data[8] != 1 ||
	    end < TLV_HEADER_SIZE + 6 || end > EEPROM_SIZE)
		return false;

	/* The checksum covers the final CRC TLV's type and length too. */
	if (data[end - 6] != TLV_CRC32 || data[end - 5] != 4 ||
	    onie_crc32(data, end - 4) != read_be32(data + end - 4))
		return false;

	end -= 6;
	for (size_t pos = TLV_HEADER_SIZE; pos < end; ) {
		if (end - pos < 2)
			return false;
		uint8_t type = data[pos++];
		uint8_t len = data[pos++];

		if (!type || type == 0xff || type == TLV_CRC32 || len > end - pos)
			return false;
		switch (type) {
		case TLV_PRODUCT:
			if (info->product || !len)
				return false;
			info->product = data + pos;
			info->product_len = len;
			break;
		case TLV_BASE_MAC:
			if (!seen_base && valid_mac(data + pos, len))
				info->base_mac = data + pos;
			else
				info->base_mac = NULL;
			seen_base = true;
			break;
		case TLV_MAC_COUNT:
			info->mac_count = !seen_count && len == 2 ? read_be16(data + pos) : 0;
			seen_count = true;
			break;
		}
		pos += len;
	}

	return info->product != NULL;
}

#define BPI_F3_DTB "k1-bananapi-f3.dtb"

static const char *board_dtb(const struct board_info *info)
{
	static const struct {
		const char *product;
		const char *dtb;
	} boards[] = {
		{ "k1-bananapi-f3", BPI_F3_DTB },
	};

	for (size_t i = 0; i < ARRAY_SIZE(boards); i++) {
		if (info->product_len == strlen(boards[i].product) &&
		    !memcmp(info->product, boards[i].product, info->product_len))
			return boards[i].dtb;
	}
	return NULL;
}

static bool ethernet_addresses(const struct board_info *info)
{
	const uint8_t *base = info->base_mac;
	unsigned int count = info->mac_count;

	/* The allocated block must stay within one vendor prefix. */
	if (!base || count < ETH_PORTS || (read_be32(base + 2) & 0xffffff) > 0x1000000 - count)
		return false;
	for (unsigned int port = 0; port < ETH_PORTS; port++) {
		memcpy(mac[port], base, MAC_LEN);
		write_be32(mac[port] + 2, read_be32(base + 2) + port);
	}
	return true;
}

static const uint8_t *existing_mac(const struct device_tree_node *node)
{
	const void *data;
	size_t len;

	if (!node)
		return NULL;
	dt_find_bin_prop(node, "mac-address", &data, &len);
	if (valid_mac(data, len))
		return data;
	dt_find_bin_prop(node, "local-mac-address", &data, &len);
	return valid_mac(data, len) ? data : NULL;
}

static int fixup_ethernet(struct device_tree_fixup *fixup, struct device_tree *tree)
{
	struct device_tree_node *ports[] = {
		dt_find_node_by_alias(tree, "ethernet0"),
		dt_find_node_by_alias(tree, "ethernet1"),
	};
	const uint8_t *existing[] = { existing_mac(ports[0]), existing_mac(ports[1]) };

	if (ports[0] == ports[1])
		return 0;
	for (unsigned int i = 0; i < ETH_PORTS; i++) {
		if (!ports[i] || existing[i])
			continue;
		if (existing[i ^ 1] && !memcmp(existing[i ^ 1], mac[i], MAC_LEN))
			continue;
		dt_add_bin_prop(ports[i], "local-mac-address", mac[i], MAC_LEN);
	}
	return 0;
}

static void prepare_fdt(void *unused)
{
	static struct device_tree_fixup ethernet = { .fixup = fixup_ethernet };
	struct board_info info = { 0 };
	uint8_t data[EEPROM_SIZE];
	const char *name = BPI_F3_DTB;
	struct fdt_header *fdt;
	size_t size;

	if (read_eeprom(data) || !parse_eeprom(data, &info)) {
		printk(BIOS_WARNING, "K1: No valid board EEPROM, using %s\n", name);
	} else {
		name = board_dtb(&info);
		if (!name)
			die("K1: Unsupported EEPROM product %.*s\n",
			    (int)info.product_len, (const char *)info.product);
		if (ethernet_addresses(&info))
			list_insert_after(&ethernet.list_node, &device_tree_fixups);
		else
			printk(BIOS_WARNING, "K1: No valid Ethernet addresses in EEPROM\n");
	}

	fdt = cbfs_map(name, &size);
	if (!fdt || size < sizeof(*fdt) || read_be32(&fdt->totalsize) != size ||
	    !fdt_is_valid(fdt))
		die("K1: Invalid device tree %s in CBFS\n", name);

	printk(BIOS_INFO, "K1: Using %s\n", name);
	HLS()->fdt = fdt;
}

BOOT_STATE_INIT_ENTRY(BS_WRITE_TABLES, BS_ON_EXIT, prepare_fdt, NULL);

struct chip_operations mainboard_ops = {
	.name = "SpacemiT K1",
};
