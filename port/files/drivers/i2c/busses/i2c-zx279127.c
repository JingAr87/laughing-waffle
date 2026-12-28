// SPDX-License-Identifier: GPL-2.0-only
/*
 * ZTE / Sanechips ZX279127 / ZX279128S I2C master controller driver
 *
 * Register layout verified from stock ZX279128S (F6600P) Linux 4.1.25 vmlinux:
 *   0x04  CMD        0x01=idle, 0x41=write, 0x51=read, 0x61=comb_rw (+0x02 10-bit)
 *   0x0c  ADDR_H     bits[9:7] of slave address
 *   0x10  ADDR_L     bits[6:0] of slave address
 *   0x14  CLK_DIV    clock divider
 *   0x1c  TXF_CTRL   FIFO control (0x1f)
 *   0x20  RX_SIZE    (rx_len - 1) & 0x1f (32-byte hardware FIFO)
 *   0x24  DATA       8-bit TX/RX FIFO register
 *   0x28  STAT       bit1=NACK, bit2=ARB_LOST, bit3=TIMEOUT, bit6=BUSY; write 0x80 to clear
 *   0x2c  TXF_STAT   bit0=FULL, bit1=EMPTY
 *   0x30  RXF_STAT   bit0=FULL, bit1=EMPTY
 */

#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/err.h>
#include <linux/i2c.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>

#define ZX_I2C_CMD		0x04
#define ZX_I2C_ADDR_H		0x0c
#define ZX_I2C_ADDR_L		0x10
#define ZX_I2C_CLK_DIV		0x14
#define ZX_I2C_TXF_CTRL		0x1c
#define ZX_I2C_RX_SIZE		0x20
#define ZX_I2C_DATA		0x24
#define ZX_I2C_STAT		0x28
#define ZX_I2C_TXF_STAT		0x2c
#define ZX_I2C_RXF_STAT		0x30

#define ZX_CMD_IDLE		0x01
#define ZX_CMD_10BIT		0x02
#define ZX_CMD_WRITE		0x41
#define ZX_CMD_READ		0x51
#define ZX_CMD_COMB_RW		0x61

#define ZX_STAT_NACK		BIT(1)
#define ZX_STAT_ARB_LOST	BIT(2)
#define ZX_STAT_TIMEOUT		BIT(3)
#define ZX_STAT_BUSY		BIT(6)
#define ZX_STAT_CLR		BIT(7)

#define ZX_FIFO_FULL		BIT(0)
#define ZX_FIFO_EMPTY		BIT(1)
#define ZX_FIFO_DEPTH		32

struct zx_i2c {
	void __iomem *base;
	struct clk *wclk;
	struct clk *pclk;
	struct i2c_adapter adap;
	u32 bus_freq;
};

static void zx_i2c_hw_init(struct zx_i2c *i2c)
{
	unsigned long rate = clk_get_rate(i2c->wclk);
	u32 div;

	/* Match stock ZX279128S divider: (rate * 3) / (2 * bus_freq) - 1, min 2 */
	if (rate && i2c->bus_freq) {
		u64 num = (u64)rate * 3;
		div = div64_u64(num, (u64)i2c->bus_freq * 2);
		if (div > 0)
			div -= 1;
	} else {
		div = 374;
	}
	if (div < 2)
		div = 2;

	writel(ZX_CMD_IDLE, i2c->base + ZX_I2C_CMD);
	writel(div, i2c->base + ZX_I2C_CLK_DIV);
	writel(ZX_FIFO_DEPTH - 1, i2c->base + ZX_I2C_TXF_CTRL);
	writel(ZX_FIFO_DEPTH - 1, i2c->base + ZX_I2C_RX_SIZE);
	writel(ZX_STAT_CLR, i2c->base + ZX_I2C_STAT);
}

static int zx_i2c_wait_done(struct zx_i2c *i2c, bool is_read)
{
	int tries = 3000;
	u32 stat, fstat;
	int ret = -ETIMEDOUT;

	while (tries-- > 0) {
		udelay(10);
		stat = readl(i2c->base + ZX_I2C_STAT);
		if (stat & ZX_STAT_NACK) {
			ret = -ENXIO;
			break;
		}
		if (stat & ZX_STAT_ARB_LOST) {
			ret = -EAGAIN;
			break;
		}
		if (stat & ZX_STAT_TIMEOUT) {
			ret = -ETIMEDOUT;
			break;
		}

		if (is_read) {
			fstat = readl(i2c->base + ZX_I2C_RXF_STAT);
			if (!(fstat & ZX_FIFO_EMPTY) && !(stat & ZX_STAT_BUSY)) {
				ret = 0;
				break;
			}
		} else {
			fstat = readl(i2c->base + ZX_I2C_TXF_STAT);
			if ((fstat & ZX_FIFO_EMPTY) && !(stat & ZX_STAT_BUSY)) {
				ret = 0;
				break;
			}
		}
	}

	writel(ZX_STAT_CLR, i2c->base + ZX_I2C_STAT);
	return ret;
}

static void zx_i2c_set_addr(struct zx_i2c *i2c, u16 addr, u16 flags)
{
	writel(addr & 0x7f, i2c->base + ZX_I2C_ADDR_L);
	writel((flags & I2C_M_TEN) ? ((addr >> 7) & 0x7) : 0,
	       i2c->base + ZX_I2C_ADDR_H);
}

static int zx_i2c_write_msg(struct zx_i2c *i2c, struct i2c_msg *msg)
{
	u32 cmd = ZX_CMD_WRITE | ((msg->flags & I2C_M_TEN) ? ZX_CMD_10BIT : 0);
	u16 i, chunk;
	int ret;

	zx_i2c_set_addr(i2c, msg->addr, msg->flags);

	chunk = min_t(u16, msg->len, ZX_FIFO_DEPTH);
	for (i = 0; i < chunk; i++)
		writel(msg->buf[i], i2c->base + ZX_I2C_DATA);

	writel(cmd, i2c->base + ZX_I2C_CMD);

	for (; i < msg->len; i++) {
		int tries = 200;

		while ((readl(i2c->base + ZX_I2C_TXF_STAT) & ZX_FIFO_FULL) && tries--)
			udelay(10);
		if (tries < 0) {
			ret = -ETIMEDOUT;
			goto out;
		}
		writel(msg->buf[i], i2c->base + ZX_I2C_DATA);
	}

	ret = zx_i2c_wait_done(i2c, false);
out:
	writel(ZX_CMD_IDLE, i2c->base + ZX_I2C_CMD);
	return ret;
}

static int zx_i2c_read_msg(struct zx_i2c *i2c, struct i2c_msg *msg)
{
	u32 cmd = ZX_CMD_READ | ((msg->flags & I2C_M_TEN) ? ZX_CMD_10BIT : 0);
	u16 off = 0;
	int ret = 0;

	while (off < msg->len) {
		u16 chunk = min_t(u16, msg->len - off, ZX_FIFO_DEPTH);
		u16 i;

		writel(ZX_FIFO_DEPTH - 1, i2c->base + ZX_I2C_TXF_CTRL);
		writel((chunk - 1) & 0x1f, i2c->base + ZX_I2C_RX_SIZE);
		zx_i2c_set_addr(i2c, msg->addr, msg->flags);
		writel(cmd, i2c->base + ZX_I2C_CMD);

		ret = zx_i2c_wait_done(i2c, true);
		if (ret)
			goto out;

		for (i = 0; i < chunk; i++) {
			int tries = 200;

			while ((readl(i2c->base + ZX_I2C_RXF_STAT) & ZX_FIFO_EMPTY) && tries--)
				udelay(10);
			if (tries < 0) {
				ret = -ETIMEDOUT;
				goto out;
			}
			msg->buf[off + i] = readl(i2c->base + ZX_I2C_DATA) & 0xff;
		}
		writel(ZX_CMD_IDLE, i2c->base + ZX_I2C_CMD);
		off += chunk;
	}

out:
	writel(ZX_CMD_IDLE, i2c->base + ZX_I2C_CMD);
	return ret;
}

/* Combined write (reg addr) + repeated-START read (up to 32 bytes) */
static int zx_i2c_comb_rw(struct zx_i2c *i2c, struct i2c_msg *wmsg,
			  struct i2c_msg *rmsg)
{
	u32 cmd = ZX_CMD_COMB_RW | ((wmsg->flags & I2C_M_TEN) ? ZX_CMD_10BIT : 0);
	u16 i;
	int ret;

	writel(ZX_FIFO_DEPTH - 1, i2c->base + ZX_I2C_TXF_CTRL);
	writel((rmsg->len - 1) & 0x1f, i2c->base + ZX_I2C_RX_SIZE);
	zx_i2c_set_addr(i2c, wmsg->addr, wmsg->flags);

	for (i = 0; i < wmsg->len; i++)
		writel(wmsg->buf[i], i2c->base + ZX_I2C_DATA);

	writel(cmd, i2c->base + ZX_I2C_CMD);

	ret = zx_i2c_wait_done(i2c, true);
	if (ret)
		goto out;

	for (i = 0; i < rmsg->len; i++) {
		int tries = 200;

		while ((readl(i2c->base + ZX_I2C_RXF_STAT) & ZX_FIFO_EMPTY) && tries--)
			udelay(10);
		if (tries < 0) {
			ret = -ETIMEDOUT;
			goto out;
		}
		rmsg->buf[i] = readl(i2c->base + ZX_I2C_DATA) & 0xff;
	}

out:
	writel(ZX_CMD_IDLE, i2c->base + ZX_I2C_CMD);
	return ret;
}

static int zx_i2c_xfer(struct i2c_adapter *adap, struct i2c_msg *msgs, int num)
{
	struct zx_i2c *i2c = i2c_get_adapdata(adap);
	int i, ret;

	if (num == 2 &&
	    !(msgs[0].flags & I2C_M_RD) &&
	    (msgs[1].flags & I2C_M_RD) &&
	    msgs[0].addr == msgs[1].addr &&
	    msgs[0].len > 0 && msgs[0].len <= ZX_FIFO_DEPTH &&
	    msgs[1].len > 0 && msgs[1].len <= ZX_FIFO_DEPTH) {
		ret = zx_i2c_comb_rw(i2c, &msgs[0], &msgs[1]);
		return ret ? ret : 2;
	}

	for (i = 0; i < num; i++) {
		if (msgs[i].flags & I2C_M_RD)
			ret = zx_i2c_read_msg(i2c, &msgs[i]);
		else
			ret = zx_i2c_write_msg(i2c, &msgs[i]);
		if (ret)
			return ret;
	}

	return num;
}

static u32 zx_i2c_func(struct i2c_adapter *adap)
{
	return I2C_FUNC_I2C | I2C_FUNC_SMBUS_EMUL;
}

static const struct i2c_algorithm zx_i2c_algo = {
	.xfer = zx_i2c_xfer,
	.functionality = zx_i2c_func,
};

static int zx_i2c_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct zx_i2c *i2c;
	int ret;

	i2c = devm_kzalloc(dev, sizeof(*i2c), GFP_KERNEL);
	if (!i2c)
		return -ENOMEM;

	i2c->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(i2c->base))
		return PTR_ERR(i2c->base);

	i2c->pclk = devm_clk_get_optional_enabled(dev, "pclk");
	if (IS_ERR(i2c->pclk))
		return dev_err_probe(dev, PTR_ERR(i2c->pclk), "failed to get pclk\n");

	i2c->wclk = devm_clk_get_enabled(dev, "wclk");
	if (IS_ERR(i2c->wclk))
		return dev_err_probe(dev, PTR_ERR(i2c->wclk), "failed to get wclk\n");

	if (of_property_read_u32(dev->of_node, "clock-frequency", &i2c->bus_freq))
		i2c->bus_freq = 100000;

	zx_i2c_hw_init(i2c);

	i2c->adap.owner = THIS_MODULE;
	i2c->adap.algo = &zx_i2c_algo;
	i2c->adap.dev.parent = dev;
	i2c->adap.dev.of_node = dev->of_node;
	i2c->adap.nr = pdev->id;
	snprintf(i2c->adap.name, sizeof(i2c->adap.name), "zx279127-i2c");
	i2c_set_adapdata(&i2c->adap, i2c);

	platform_set_drvdata(pdev, i2c);

	ret = i2c_add_adapter(&i2c->adap);
	if (ret)
		return ret;

	dev_info(dev, "zx279127-i2c registered (wclk=%lu Hz, bus=%u Hz)\n",
		 clk_get_rate(i2c->wclk), i2c->bus_freq);
	return 0;
}

static void zx_i2c_remove(struct platform_device *pdev)
{
	struct zx_i2c *i2c = platform_get_drvdata(pdev);

	i2c_del_adapter(&i2c->adap);
}

static const struct of_device_id zx_i2c_of_match[] = {
	{ .compatible = "zte,zx279127-i2c" },
	{ .compatible = "zte,ZX279127-i2c" },
	{ }
};
MODULE_DEVICE_TABLE(of, zx_i2c_of_match);

static struct platform_driver zx_i2c_driver = {
	.probe = zx_i2c_probe,
	.remove = zx_i2c_remove,
	.driver = {
		.name = "zx279127-i2c",
		.of_match_table = zx_i2c_of_match,
	},
};
module_platform_driver(zx_i2c_driver);

MODULE_DESCRIPTION("ZTE/Sanechips ZX279127/ZX279128S I2C master driver");
MODULE_LICENSE("GPL");
