// SPDX-License-Identifier: GPL-2.0-only
#include <delay.h>
#include <device/mmio.h>
#include <drivers/i2c/designware/dw_i2c_regs.h>
#include <soc/smbus.h>
#include <timer.h>

#define I2C0_BASE		0x7040005000ULL
#define I2C_CLOCK		((void *)0x7050002004ULL)
#define I2C_RESET		((void *)0x7050003000ULL)
#define APB_I2C_GATE		BIT(23)
#define I2C_RESET_N(bus)	BIT(13 + (bus))
#define CMD_RESTART		BIT(10)
#define ABORT_7BIT_ADDR_NACK	BIT(0)
#define ABORT_REASONS		(BIT(23) - 1) /* Upper bits count flushed FIFO entries. */
#define SS_SCL_COUNT		2500
#define TIMEOUT_US		35000

struct controller {
	struct dw_i2c_regs *regs;
	uint32_t clock, reset, con, addr, high, low, mask, enable;
	bool saved;
};

static bool enable(struct dw_i2c_regs *r, uint32_t value)
{
	write32(&r->enable, value);
	return wait_us(TIMEOUT_US, (read32(&r->enable_status) & ENABLE_CONTROLLER) == value);
}

static bool prepare(struct controller *c, unsigned int bus, uint8_t addr)
{
	struct dw_i2c_regs *r = c->regs;

	c->clock = read32(I2C_CLOCK);
	c->reset = read32(I2C_RESET);
	setbits32(I2C_CLOCK, APB_I2C_GATE);
	setbits32(I2C_RESET, I2C_RESET_N(bus));
	udelay(100);
	if (read32(&r->comp_type) != DW_I2C_COMP_TYPE ||
	    read32(&r->status) & STATUS_ACTIVITY || read32(&r->rx_level) ||
	    read32(&r->tx_level) || read32(&r->enable) & ~ENABLE_CONTROLLER)
		return false;

	c->con = read32(&r->control);
	c->addr = read32(&r->target_addr);
	c->high = read32(&r->ss_scl_hcnt);
	c->low = read32(&r->ss_scl_lcnt);
	c->mask = read32(&r->intr_mask);
	c->enable = read32(&r->enable);
	c->saved = true;
	write32(&r->intr_mask, 0);
	if (!enable(r, 0))
		return false;
	read32(&r->clear_intr);
	write32(&r->control, CONTROL_MASTER_MODE | CONTROL_SPEED_SS |
		CONTROL_SLAVE_DISABLE | CONTROL_RESTART_ENABLE);
	write32(&r->target_addr, addr);
	write32(&r->ss_scl_hcnt, SS_SCL_COUNT);
	write32(&r->ss_scl_lcnt, SS_SCL_COUNT);
	return enable(r, ENABLE_CONTROLLER);
}

static bool restore(struct controller *c, unsigned int bus)
{
	struct dw_i2c_regs *r = c->regs;
	bool ok = true;

	if (c->saved) {
		ok = enable(r, 0);
		if (ok) {
			read32(&r->clear_intr);
			write32(&r->control, c->con);
			write32(&r->target_addr, c->addr);
			write32(&r->ss_scl_hcnt, c->high);
			write32(&r->ss_scl_lcnt, c->low);
			write32(&r->intr_mask, c->mask);
			ok = enable(r, c->enable);
		}
	}

	if (!(c->reset & I2C_RESET_N(bus)))
		clrbits32(I2C_RESET, I2C_RESET_N(bus));
	if (!(c->clock & APB_I2C_GATE))
		clrbits32(I2C_CLOCK, APB_I2C_GATE);
	return ok;
}

static int wait_flag(struct dw_i2c_regs *r, const void *reg, uint32_t mask)
{
	struct stopwatch sw;

	stopwatch_init_usecs_expire(&sw, TIMEOUT_US);
	do {
		uint32_t intr = read32(&r->raw_intr_stat);

		if (intr & INTR_STAT_TX_ABORT) {
			uint32_t cause = read32(&r->tx_abort_source) & ABORT_REASONS;

			return cause == ABORT_7BIT_ADDR_NACK ?
				SG2044_SMBUS_ADDR_NACK : SG2044_SMBUS_ERROR;
		}
		if ((reg == &r->raw_intr_stat ? intr : read32(reg)) & mask)
			return 0;
	} while (!stopwatch_expired(&sw));
	return SG2044_SMBUS_ERROR;
}

static int queue(struct dw_i2c_regs *r, uint32_t cmd)
{
	int ret = wait_flag(r, &r->status, STATUS_TX_FIFO_NOT_FULL);

	if (!ret)
		write32(&r->cmd_data, cmd);
	return ret;
}

static int receive(struct dw_i2c_regs *r, uint32_t flags, uint8_t *value)
{
	int ret = queue(r, CMD_DATA_CMD | flags);

	if (!ret)
		ret = wait_flag(r, &r->status, STATUS_RX_FIFO_NOT_EMPTY);
	if (!ret)
		*value = read32(&r->cmd_data);
	return ret;
}

/* A block read obtains its length from the slave before issuing STOP. */
static int transfer(unsigned int bus, uint8_t addr, const uint8_t *tx, size_t txlen,
		    uint8_t *rx, bool block)
{
	if (bus > 1 || !txlen)
		return SG2044_SMBUS_ERROR;
	struct controller c = { .regs = (void *)(I2C0_BASE + bus * 0x1000) };
	struct dw_i2c_regs *r = c.regs;
	int ret = SG2044_SMBUS_ERROR;

	if (!prepare(&c, bus, addr))
		goto out;

	for (size_t i = 0; i < txlen; i++) {
		ret = queue(r, tx[i] | (!rx && i + 1 == txlen ? CMD_DATA_STOP : 0));
		if (ret)
			goto out;
	}

	uint8_t len = 1;
	uint32_t restart = CMD_RESTART;

	if (block) {
		ret = receive(r, CMD_RESTART, &len);
		if (ret)
			goto out;
		if (!len || len > SG2044_SMBUS_BLOCK_MAX) {
			uint8_t discard;

			if (!receive(r, CMD_DATA_STOP, &discard))
				wait_flag(r, &r->raw_intr_stat, INTR_STAT_STOP_DET);
			ret = SG2044_SMBUS_ERROR;
			goto out;
		}
		restart = 0;
	}
	if (rx) {
		for (size_t i = 0; i < len; i++) {
			ret = receive(r, restart | (i + 1 == len ? CMD_DATA_STOP : 0), &rx[i]);
			if (ret)
				goto out;
			restart = 0;
		}
	}
	ret = wait_flag(r, &r->raw_intr_stat, INTR_STAT_STOP_DET);
	if (!ret)
		ret = rx ? len : txlen;
out:
	return restore(&c, bus) ? ret : SG2044_SMBUS_ERROR;
}

int sg2044_smbus_write(unsigned int bus, uint8_t addr, const uint8_t *data, size_t len)
{
	return transfer(bus, addr, data, len, NULL, false);
}

int sg2044_smbus_read_byte(unsigned int bus, uint8_t addr, uint8_t cmd, uint8_t *data)
{
	return transfer(bus, addr, &cmd, 1, data, false);
}

int sg2044_smbus_read_block(unsigned int bus, uint8_t addr, uint8_t cmd,
			    uint8_t data[SG2044_SMBUS_BLOCK_MAX])
{
	return transfer(bus, addr, &cmd, 1, data, true);
}
