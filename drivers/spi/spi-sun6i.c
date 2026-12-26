// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * Copyright (C) 2012 - 2014 Allwinner Tech
 * Pan Nan <pannan@allwinnertech.com>
 *
 * Copyright (C) 2014 Maxime Ripard
 * Maxime Ripard <maxime.ripard@free-electrons.com>
 */

#include <linux/bitfield.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/reset.h>
#include <linux/scatterlist.h>
#include <linux/dmaengine.h>

#include <linux/spi/spi.h>
#include <linux/spi/spi-mem.h>

#define SUN6I_AUTOSUSPEND_TIMEOUT	2000

#define SUN6I_FIFO_DEPTH		128
#define SUN8I_FIFO_DEPTH		64

#define SUN6I_GBL_CTL_REG		0x04
#define SUN6I_GBL_CTL_BUS_ENABLE		BIT(0)
#define SUN6I_GBL_CTL_MASTER			BIT(1)
#define SUN6I_GBL_CTL_MODE_SEL			BIT(2)
#define SUN6I_GBL_CTL_TP			BIT(7)
#define SUN6I_GBL_CTL_RST			BIT(31)

#define SUN6I_TFR_CTL_REG		0x08
#define SUN6I_TFR_CTL_CPHA			BIT(0)
#define SUN6I_TFR_CTL_CPOL			BIT(1)
#define SUN6I_TFR_CTL_SPOL			BIT(2)
#define SUN6I_TFR_CTL_CS_MASK			0x30
#define SUN6I_TFR_CTL_CS(cs)			(((cs) << 4) & SUN6I_TFR_CTL_CS_MASK)
#define SUN6I_TFR_CTL_CS_MANUAL			BIT(6)
#define SUN6I_TFR_CTL_CS_LEVEL			BIT(7)
#define SUN6I_TFR_CTL_DHB			BIT(8)
#define SUN6I_TFR_CTL_SDC			BIT(11)
#define SUN6I_TFR_CTL_FBS			BIT(12)
#define SUN6I_TFR_CTL_SDM			BIT(13)
#define SUN6I_TFR_CTL_SDC1			BIT(15)
#define SUN6I_TFR_CTL_XCH			BIT(31)

#define SUN6I_INT_CTL_REG		0x10
#define SUN6I_INT_CTL_RF_RDY			BIT(0)
#define SUN6I_INT_CTL_TF_ERQ			BIT(4)
#define SUN6I_INT_CTL_RF_OVF			BIT(8)
#define SUN6I_INT_CTL_TC			BIT(12)

#define SUN6I_INT_STA_REG		0x14

#define SUN6I_FIFO_CTL_REG		0x18
#define SUN6I_FIFO_CTL_RF_RDY_TRIG_LEVEL_MASK	0xff
#define SUN6I_FIFO_CTL_RF_DRQ_EN		BIT(8)
#define SUN6I_FIFO_CTL_RF_RDY_TRIG_LEVEL_BITS	0
#define SUN6I_FIFO_CTL_RF_RST			BIT(15)
#define SUN6I_FIFO_CTL_TF_ERQ_TRIG_LEVEL_MASK	0xff
#define SUN6I_FIFO_CTL_TF_ERQ_TRIG_LEVEL_BITS	16
#define SUN6I_FIFO_CTL_TF_DRQ_EN		BIT(24)
#define SUN6I_FIFO_CTL_TF_RST			BIT(31)

#define SUN6I_FIFO_STA_REG		0x1c
#define SUN6I_FIFO_STA_RF_CNT_MASK		GENMASK(7, 0)
#define SUN6I_FIFO_STA_TF_CNT_MASK		GENMASK(23, 16)

#define SUN6I_CLK_CTL_REG		0x24
#define SUN6I_CLK_CTL_CDR2_MASK			0xff
#define SUN6I_CLK_CTL_CDR2(div)			(((div) & SUN6I_CLK_CTL_CDR2_MASK) << 0)
#define SUN6I_CLK_CTL_CDR1_MASK			0xf
#define SUN6I_CLK_CTL_CDR1(div)			(((div) & SUN6I_CLK_CTL_CDR1_MASK) << 8)
#define SUN6I_CLK_CTL_DRS			BIT(12)

#define SUN6I_MAX_XFER_SIZE		0xffffff

#define SUN6I_BURST_CNT_REG		0x30

#define SUN6I_XMIT_CNT_REG		0x34

#define SUN6I_BURST_CTL_CNT_REG		0x38
#define SUN6I_BURST_CTL_CNT_STC_MASK		GENMASK(23, 0)
#define SUN6I_BURST_CTL_CNT_DRM			BIT(28)
#define SUN6I_BURST_CTL_CNT_QUAD_EN		BIT(29)

#define SUN6I_TXDATA_REG		0x200
#define SUN6I_RXDATA_REG		0x300

struct sun6i_spi_cfg {
	unsigned long		fifo_depth;
	bool			has_clk_ctl;
	bool			has_new_sample_mode;
	bool			has_rx_dma_4byte;
	bool			has_mem_ops;
	u32			mode_bits;
};

struct sun6i_spi {
	struct spi_controller	*host;
	void __iomem		*base_addr;
	dma_addr_t		dma_addr_rx;
	dma_addr_t		dma_addr_tx;
	struct clk		*hclk;
	struct clk		*mclk;
	struct reset_control	*rstc;

	struct completion	done;
	struct completion	dma_rx_done;

	const u8		*tx_buf;
	u8			*rx_buf;
	int			len;
	u32			cur_speed_hz;
	u32			cur_effective_speed_hz;
	const struct sun6i_spi_cfg *cfg;
};

static inline u32 sun6i_spi_read(struct sun6i_spi *sspi, u32 reg)
{
	return readl(sspi->base_addr + reg);
}

static inline void sun6i_spi_write(struct sun6i_spi *sspi, u32 reg, u32 value)
{
	writel(value, sspi->base_addr + reg);
}

static inline u32 sun6i_spi_get_rx_fifo_count(struct sun6i_spi *sspi)
{
	u32 reg = sun6i_spi_read(sspi, SUN6I_FIFO_STA_REG);

	return FIELD_GET(SUN6I_FIFO_STA_RF_CNT_MASK, reg);
}

static inline u32 sun6i_spi_get_tx_fifo_count(struct sun6i_spi *sspi)
{
	u32 reg = sun6i_spi_read(sspi, SUN6I_FIFO_STA_REG);

	return FIELD_GET(SUN6I_FIFO_STA_TF_CNT_MASK, reg);
}

static inline void sun6i_spi_disable_interrupt(struct sun6i_spi *sspi, u32 mask)
{
	u32 reg = sun6i_spi_read(sspi, SUN6I_INT_CTL_REG);

	reg &= ~mask;
	sun6i_spi_write(sspi, SUN6I_INT_CTL_REG, reg);
}

static inline void sun6i_spi_drain_fifo(struct sun6i_spi *sspi)
{
	u32 len;
	u8 byte;

	/* See how much data is available */
	len = sun6i_spi_get_rx_fifo_count(sspi);

	while (len--) {
		byte = readb(sspi->base_addr + SUN6I_RXDATA_REG);
		if (sspi->rx_buf)
			*sspi->rx_buf++ = byte;
	}
}

static inline void sun6i_spi_fill_fifo(struct sun6i_spi *sspi)
{
	u32 cnt;
	int len;
	u8 byte;

	/* See how much data we can fit */
	cnt = sspi->cfg->fifo_depth - sun6i_spi_get_tx_fifo_count(sspi);

	len = min((int)cnt, sspi->len);

	while (len--) {
		byte = sspi->tx_buf ? *sspi->tx_buf++ : 0;
		writeb(byte, sspi->base_addr + SUN6I_TXDATA_REG);
		sspi->len--;
	}
}

static void sun6i_spi_set_cs(struct spi_device *spi, bool enable)
{
	struct sun6i_spi *sspi = spi_controller_get_devdata(spi->controller);
	u32 reg;

	reg = sun6i_spi_read(sspi, SUN6I_TFR_CTL_REG);
	reg &= ~SUN6I_TFR_CTL_CS_MASK;
	reg |= SUN6I_TFR_CTL_CS(spi_get_chipselect(spi, 0));

	if (enable)
		reg |= SUN6I_TFR_CTL_CS_LEVEL;
	else
		reg &= ~SUN6I_TFR_CTL_CS_LEVEL;

	sun6i_spi_write(sspi, SUN6I_TFR_CTL_REG, reg);
}

static size_t sun6i_spi_max_transfer_size(struct spi_device *spi)
{
	return SUN6I_MAX_XFER_SIZE - 1;
}

static void sun6i_spi_dma_rx_cb(void *param)
{
	struct sun6i_spi *sspi = param;

	complete(&sspi->dma_rx_done);
}

static int sun6i_spi_reset_fifo(struct sun6i_spi *sspi)
{
	u32 reg = SUN6I_FIFO_CTL_RF_RST | SUN6I_FIFO_CTL_TF_RST;

	sun6i_spi_write(sspi, SUN6I_FIFO_CTL_REG, reg);

	return readl_poll_timeout_atomic(sspi->base_addr + SUN6I_FIFO_CTL_REG,
					 reg,
					 !(reg & (SUN6I_FIFO_CTL_RF_RST |
						  SUN6I_FIFO_CTL_TF_RST)),
					 1, 1000);
}

static int sun6i_spi_set_speed(struct sun6i_spi *sspi, u32 speed_hz,
			       u32 *effective_speed_hz)
{
	unsigned int div, div_cdr1, div_cdr2;
	int ret;
	u32 reg;

	if (!speed_hz)
		return -EINVAL;

	if (sspi->cfg->has_clk_ctl) {
		unsigned int mclk_rate = clk_get_rate(sspi->mclk);

		/* Ensure that we have a parent clock fast enough */
		if (mclk_rate < (2 * speed_hz)) {
			ret = clk_set_rate(sspi->mclk, 2 * speed_hz);
			if (ret)
				return ret;
			mclk_rate = clk_get_rate(sspi->mclk);
		}

		if (!mclk_rate)
			return -EINVAL;

		/*
		 * Setup clock divider.
		 *
		 * We have two choices there. Either we can use the clock
		 * divide rate 1, which is calculated thanks to this formula:
		 * SPI_CLK = MOD_CLK / (2 ^ cdr)
		 * Or we can use CDR2, which is calculated with the formula:
		 * SPI_CLK = MOD_CLK / (2 * (cdr + 1))
		 * Whether we use the former or the latter is set through the
		 * DRS bit.
		 *
		 * First try CDR2, and if we can't reach the expected
		 * frequency, fall back to CDR1.
		 */
		div_cdr1 = DIV_ROUND_UP(mclk_rate, speed_hz);
		div_cdr2 = DIV_ROUND_UP(div_cdr1, 2);
		if (div_cdr2 <= (SUN6I_CLK_CTL_CDR2_MASK + 1)) {
			reg = SUN6I_CLK_CTL_CDR2(div_cdr2 - 1) |
			      SUN6I_CLK_CTL_DRS;
			sun6i_spi_write(sspi, SUN6I_CLK_CTL_REG, reg);
			*effective_speed_hz = mclk_rate / (2 * div_cdr2);
			return 0;
		}

		div = min(SUN6I_CLK_CTL_CDR1_MASK, order_base_2(div_cdr1));
		reg = SUN6I_CLK_CTL_CDR1(div);
		sun6i_spi_write(sspi, SUN6I_CLK_CTL_REG, reg);
		*effective_speed_hz = mclk_rate / (1 << div);
		return 0;
	}

	if (speed_hz != sspi->cur_speed_hz) {
		unsigned long eff_rate;

		ret = clk_set_rate(sspi->mclk, speed_hz);
		if (ret)
			return ret;

		eff_rate = clk_get_rate(sspi->mclk);
		if (!eff_rate)
			return -EINVAL;

		sspi->cur_effective_speed_hz = eff_rate;
		sspi->cur_speed_hz = speed_hz;

		reg = sun6i_spi_read(sspi, SUN6I_TFR_CTL_REG);
		if (sspi->cfg->has_new_sample_mode) {
			/*
			 * New sample mode timing (GBL_CTL MODE_SEL=1):
			 * - 0 cycle delay   : CLK <  60MHz SDM=1 SDC=0 SDC1=0
			 * - 0.5 cycle delay : CLK >= 60MHz SDM=0 SDC=0 SDC1=0
			 */
			reg &= ~(SUN6I_TFR_CTL_SDM | SUN6I_TFR_CTL_SDC |
				 SUN6I_TFR_CTL_SDC1);
			if (sspi->cur_effective_speed_hz < 60000000)
				reg |= SUN6I_TFR_CTL_SDM;
		} else {
			/*
			 * Configure work mode.
			 *
			 * There are three work modes depending on the
			 * controller clock frequency:
			 * - normal sample mode           : CLK <= 24MHz SDM=1 SDC=0
			 * - delay half-cycle sample mode : CLK <= 40MHz SDM=0 SDC=0
			 * - delay one-cycle sample mode  : CLK >= 80MHz SDM=0 SDC=1
			 */
			reg &= ~(SUN6I_TFR_CTL_SDM | SUN6I_TFR_CTL_SDC);
			if (sspi->cur_effective_speed_hz <= 24000000)
				reg |= SUN6I_TFR_CTL_SDM;
			else if (sspi->cur_effective_speed_hz >= 80000000)
				reg |= SUN6I_TFR_CTL_SDC;
		}

		sun6i_spi_write(sspi, SUN6I_TFR_CTL_REG, reg);
	}

	*effective_speed_hz = sspi->cur_effective_speed_hz;
	return 0;
}

static void sun6i_spi_setup_tfr_ctl(struct sun6i_spi *sspi,
				    struct spi_device *spi, bool discard_rx)
{
	u32 reg = sun6i_spi_read(sspi, SUN6I_TFR_CTL_REG);

	if (spi->mode & SPI_CPOL)
		reg |= SUN6I_TFR_CTL_CPOL;
	else
		reg &= ~SUN6I_TFR_CTL_CPOL;

	if (spi->mode & SPI_CPHA)
		reg |= SUN6I_TFR_CTL_CPHA;
	else
		reg &= ~SUN6I_TFR_CTL_CPHA;

	if (spi->mode & SPI_LSB_FIRST)
		reg |= SUN6I_TFR_CTL_FBS;
	else
		reg &= ~SUN6I_TFR_CTL_FBS;

	if (discard_rx)
		reg |= SUN6I_TFR_CTL_DHB;
	else
		reg &= ~SUN6I_TFR_CTL_DHB;

	/* We want to control the chip select manually */
	reg |= SUN6I_TFR_CTL_CS_MANUAL;

	sun6i_spi_write(sspi, SUN6I_TFR_CTL_REG, reg);
}

static int sun6i_spi_config_rx_dma(struct sun6i_spi *sspi, bool aligned_4byte)
{
	struct dma_slave_config rxconf = {
		.direction = DMA_DEV_TO_MEM,
		.src_addr = sspi->dma_addr_rx,
		.src_addr_width = DMA_SLAVE_BUSWIDTH_1_BYTE,
		.src_maxburst = 8,
	};

	if (sspi->cfg->has_rx_dma_4byte && aligned_4byte) {
		rxconf.src_addr_width = DMA_SLAVE_BUSWIDTH_4_BYTES;
		rxconf.dst_addr_width = DMA_SLAVE_BUSWIDTH_4_BYTES;
		rxconf.src_maxburst = 16;
		rxconf.dst_maxburst = 16;
	}

	return dmaengine_slave_config(sspi->host->dma_rx, &rxconf);
}

static int sun6i_spi_prepare_dma(struct sun6i_spi *sspi,
				 struct spi_transfer *tfr)
{
	struct dma_async_tx_descriptor *rxdesc, *txdesc;
	struct spi_controller *host = sspi->host;
	int ret;

	rxdesc = NULL;
	if (tfr->rx_buf) {
		bool aligned = false;

		if (sspi->cfg->has_rx_dma_4byte && tfr->rx_sg.nents > 0 &&
		    IS_ALIGNED(tfr->len, 4)) {
			struct scatterlist *sg;
			unsigned int i;

			aligned = true;
			for_each_sg(tfr->rx_sg.sgl, sg, tfr->rx_sg.nents, i) {
				if (!IS_ALIGNED(sg_dma_address(sg), 4) ||
				    !IS_ALIGNED(sg_dma_len(sg), 4)) {
					aligned = false;
					break;
				}
			}
		}

		ret = sun6i_spi_config_rx_dma(sspi, aligned);
		if (ret)
			return ret;

		rxdesc = dmaengine_prep_slave_sg(host->dma_rx,
						 tfr->rx_sg.sgl,
						 tfr->rx_sg.nents,
						 DMA_DEV_TO_MEM,
						 DMA_PREP_INTERRUPT);
		if (!rxdesc)
			return -EINVAL;
		rxdesc->callback_param = sspi;
		rxdesc->callback = sun6i_spi_dma_rx_cb;
	}

	txdesc = NULL;
	if (tfr->tx_buf) {
		struct dma_slave_config txconf = {
			.direction = DMA_MEM_TO_DEV,
			.dst_addr = sspi->dma_addr_tx,
			.dst_addr_width = DMA_SLAVE_BUSWIDTH_4_BYTES,
			.dst_maxburst = 8,
		};

		ret = dmaengine_slave_config(host->dma_tx, &txconf);
		if (ret) {
			if (rxdesc)
				dmaengine_terminate_sync(host->dma_rx);
			return ret;
		}

		txdesc = dmaengine_prep_slave_sg(host->dma_tx,
						 tfr->tx_sg.sgl,
						 tfr->tx_sg.nents,
						 DMA_MEM_TO_DEV,
						 DMA_PREP_INTERRUPT);
		if (!txdesc) {
			if (rxdesc)
				dmaengine_terminate_sync(host->dma_rx);
			return -EINVAL;
		}
	}

	if (tfr->rx_buf) {
		dmaengine_submit(rxdesc);
		dma_async_issue_pending(host->dma_rx);
	}

	if (tfr->tx_buf) {
		dmaengine_submit(txdesc);
		dma_async_issue_pending(host->dma_tx);
	}

	return 0;
}

static int sun6i_spi_transfer_one(struct spi_controller *host,
				  struct spi_device *spi,
				  struct spi_transfer *tfr)
{
	struct sun6i_spi *sspi = spi_controller_get_devdata(host);
	unsigned long time_left;
	unsigned int start, end, tx_time;
	unsigned int trig_level;
	unsigned int tx_len = 0, rx_len = 0, nbits = 0;
	bool use_dma;
	int ret = 0;
	u32 reg;

	if (tfr->len > SUN6I_MAX_XFER_SIZE)
		return -EINVAL;

	reinit_completion(&sspi->done);
	reinit_completion(&sspi->dma_rx_done);
	sspi->tx_buf = tfr->tx_buf;
	sspi->rx_buf = tfr->rx_buf;
	sspi->len = tfr->len;
	use_dma = host->can_dma ? host->can_dma(host, spi, tfr) : false;

	/* Clear pending interrupts */
	sun6i_spi_write(sspi, SUN6I_INT_STA_REG, ~0);

	/* Reset FIFO */
	ret = sun6i_spi_reset_fifo(sspi);
	if (ret) {
		dev_warn(&host->dev, "timeout waiting for FIFO reset\n");
		return ret;
	}

	reg = 0;

	if (!use_dma) {
		/*
		 * Setup FIFO interrupt trigger level
		 * Here we choose 3/4 of the full fifo depth, as it's
		 * the hardcoded value used in old generation of Allwinner
		 * SPI controller. (See spi-sun4i.c)
		 */
		trig_level = sspi->cfg->fifo_depth / 4 * 3;
	} else {
		/*
		 * Setup FIFO DMA request trigger level
		 * We choose 1/2 of the full fifo depth, that value will
		 * be used as DMA burst length.
		 */
		trig_level = sspi->cfg->fifo_depth / 2;

		if (tfr->tx_buf)
			reg |= SUN6I_FIFO_CTL_TF_DRQ_EN;
		if (tfr->rx_buf)
			reg |= SUN6I_FIFO_CTL_RF_DRQ_EN;
	}

	reg |= (trig_level << SUN6I_FIFO_CTL_RF_RDY_TRIG_LEVEL_BITS) |
	       (trig_level << SUN6I_FIFO_CTL_TF_ERQ_TRIG_LEVEL_BITS);

	sun6i_spi_write(sspi, SUN6I_FIFO_CTL_REG, reg);

	/*
	 * Setup the transfer control register: Chip Select,
	 * polarities, etc. If it's a TX only transfer, discard RX data.
	 */
	sun6i_spi_setup_tfr_ctl(sspi, spi, !sspi->rx_buf);
	if (sspi->rx_buf)
		rx_len = tfr->len;

	ret = sun6i_spi_set_speed(sspi, tfr->speed_hz,
				  &tfr->effective_speed_hz);
	if (ret)
		return ret;

	/* Finally enable the bus - doing so before might raise SCK to HIGH */
	reg = sun6i_spi_read(sspi, SUN6I_GBL_CTL_REG);
	reg |= SUN6I_GBL_CTL_BUS_ENABLE;
	sun6i_spi_write(sspi, SUN6I_GBL_CTL_REG, reg);

	/* Setup the transfer now... */
	if (sspi->tx_buf) {
		tx_len = tfr->len;
		nbits = tfr->tx_nbits;
	} else if (tfr->rx_buf) {
		nbits = tfr->rx_nbits;
	}

	switch (nbits) {
	case SPI_NBITS_DUAL:
		reg = SUN6I_BURST_CTL_CNT_DRM;
		break;
	case SPI_NBITS_QUAD:
		reg = SUN6I_BURST_CTL_CNT_QUAD_EN;
		break;
	case SPI_NBITS_SINGLE:
	default:
		reg = FIELD_PREP(SUN6I_BURST_CTL_CNT_STC_MASK, tx_len);
	}

	/* Setup the counters */
	sun6i_spi_write(sspi, SUN6I_BURST_CTL_CNT_REG, reg);
	sun6i_spi_write(sspi, SUN6I_BURST_CNT_REG, tfr->len);
	sun6i_spi_write(sspi, SUN6I_XMIT_CNT_REG, tx_len);

	if (!use_dma) {
		/* Fill the TX FIFO */
		sun6i_spi_fill_fifo(sspi);
	} else {
		ret = sun6i_spi_prepare_dma(sspi, tfr);
		if (ret) {
			dev_warn(&host->dev,
				 "%s: prepare DMA failed, ret=%d",
				 dev_name(&spi->dev), ret);
			return ret;
		}
	}

	/* Enable the interrupts */
	reg = SUN6I_INT_CTL_TC;

	if (!use_dma) {
		if (rx_len > sspi->cfg->fifo_depth)
			reg |= SUN6I_INT_CTL_RF_RDY;
		if (tx_len > sspi->cfg->fifo_depth)
			reg |= SUN6I_INT_CTL_TF_ERQ;
	}

	sun6i_spi_write(sspi, SUN6I_INT_CTL_REG, reg);

	/* Start the transfer */
	reg = sun6i_spi_read(sspi, SUN6I_TFR_CTL_REG);
	sun6i_spi_write(sspi, SUN6I_TFR_CTL_REG, reg | SUN6I_TFR_CTL_XCH);

	tx_time = spi_controller_xfer_timeout(host, tfr);
	start = jiffies;
	time_left = wait_for_completion_timeout(&sspi->done,
						msecs_to_jiffies(tx_time));

	if (!use_dma) {
		sun6i_spi_drain_fifo(sspi);
	} else {
		if (time_left && rx_len) {
			/*
			 * Even though RX on the peripheral side has finished
			 * RX DMA might still be in flight
			 */
			time_left = wait_for_completion_timeout(&sspi->dma_rx_done,
								time_left);
			if (!time_left)
				dev_warn(&host->dev, "RX DMA timeout\n");
		}
	}

	end = jiffies;
	if (!time_left) {
		dev_warn(&host->dev,
			 "%s: timeout transferring %u bytes@%iHz for %i(%i)ms",
			 dev_name(&spi->dev), tfr->len, tfr->speed_hz,
			 jiffies_to_msecs(end - start), tx_time);
		ret = -ETIMEDOUT;
	}

	sun6i_spi_write(sspi, SUN6I_INT_CTL_REG, 0);

	if (ret && use_dma) {
		dmaengine_terminate_sync(host->dma_rx);
		dmaengine_terminate_sync(host->dma_tx);
	}

	return ret;
}

static int sun6i_spi_wait_tc(struct sun6i_spi *sspi, u64 xfer_us)
{
	u32 reg;

	if (xfer_us <= 250)
		return readl_poll_timeout_atomic(sspi->base_addr + SUN6I_INT_STA_REG,
						 reg, reg & SUN6I_INT_CTL_TC,
						 1, max_t(u32, 1000, xfer_us * 4));

	return readl_poll_timeout(sspi->base_addr + SUN6I_INT_STA_REG,
				  reg, reg & SUN6I_INT_CTL_TC,
				  10, max_t(u32, 10000,
					    min_t(u64, xfer_us * 4,
						  60 * USEC_PER_SEC)));
}

static bool sun6i_spi_mem_supports_op(struct spi_mem *mem,
				      const struct spi_mem_op *op)
{
	struct sun6i_spi *sspi = spi_controller_get_devdata(mem->spi->controller);
	size_t hdr_len = op->cmd.nbytes + op->addr.nbytes + op->dummy.nbytes;

	if (!spi_mem_default_supports_op(mem, op))
		return false;

	if (op->addr.nbytes > sizeof(op->addr.val))
		return false;

	/*
	 * The single-burst hardware path sends cmd, addr and dummy over 1 line
	 * (BCC.STC) before switching to the optional dual/quad data phase.
	 */
	if ((op->cmd.nbytes && op->cmd.buswidth > 1) ||
	    (op->addr.nbytes && op->addr.buswidth > 1) ||
	    (op->dummy.nbytes && op->dummy.buswidth > 1))
		return false;

	if (hdr_len > sspi->cfg->fifo_depth)
		return false;

	if (hdr_len + op->data.nbytes > SUN6I_MAX_XFER_SIZE)
		return false;

	return true;
}

static int sun6i_spi_mem_adjust_op_size(struct spi_mem *mem,
					struct spi_mem_op *op)
{
	size_t hdr_len = op->cmd.nbytes + op->addr.nbytes + op->dummy.nbytes;
	size_t max_data;

	if (hdr_len >= SUN6I_MAX_XFER_SIZE)
		return -EINVAL;

	max_data = SUN6I_MAX_XFER_SIZE - hdr_len;
	if (max_data >= 4)
		max_data = ALIGN_DOWN(max_data, 4);

	if (op->data.nbytes > max_data)
		op->data.nbytes = max_data;

	return 0;
}

static int sun6i_spi_mem_exec_op(struct spi_mem *mem,
				 const struct spi_mem_op *op)
{
	struct spi_controller *host = mem->spi->controller;
	struct sun6i_spi *sspi = spi_controller_get_devdata(host);
	struct spi_device *spi = mem->spi;
	u32 hdr_len = op->cmd.nbytes + op->addr.nbytes + op->dummy.nbytes;
	u32 tx_len = hdr_len;
	u32 rx_len = 0;
	u32 speed_hz = op->max_freq ? min(op->max_freq, spi->max_speed_hz) :
				      spi->max_speed_hz;
	u32 eff_speed;
	u64 xfer_bits, xfer_us, tail_us;
	bool use_dma = false;
	dma_addr_t dma_addr = 0;
	unsigned int i;
	u32 reg, bcc;
	u8 *rx_buf = NULL;
	int ret;

	if (op->data.dir == SPI_MEM_DATA_OUT) {
		tx_len += op->data.nbytes;
		if (op->data.buswidth > 1 || tx_len > sspi->cfg->fifo_depth)
			return -EOPNOTSUPP;
	} else if (op->data.dir == SPI_MEM_DATA_IN) {
		rx_len = op->data.nbytes;
		rx_buf = op->data.buf.in;
	}

	sun6i_spi_write(sspi, SUN6I_INT_STA_REG, ~0);
	sun6i_spi_write(sspi, SUN6I_INT_CTL_REG, 0);

	ret = sun6i_spi_reset_fifo(sspi);
	if (ret) {
		dev_warn(&host->dev, "timeout waiting for FIFO reset\n");
		return ret;
	}

	/* Program TFR_CTL (including CS_MANUAL) and speed before asserting CS */
	sun6i_spi_setup_tfr_ctl(sspi, spi, true);

	ret = sun6i_spi_set_speed(sspi, speed_hz, &eff_speed);
	if (ret)
		return ret;

	xfer_bits = (u64)hdr_len * 8;
	if (op->data.dir != SPI_MEM_NO_DATA && op->data.nbytes)
		xfer_bits += DIV_ROUND_UP_ULL((u64)op->data.nbytes * 8,
					      max_t(unsigned int,
						    op->data.buswidth, 1));
	xfer_us = DIV_ROUND_UP_ULL(xfer_bits * USEC_PER_SEC, eff_speed);
	tail_us = DIV_ROUND_UP_ULL(16ULL * USEC_PER_SEC, eff_speed);

	reg = sun6i_spi_read(sspi, SUN6I_GBL_CTL_REG);
	reg |= SUN6I_GBL_CTL_BUS_ENABLE;
	sun6i_spi_write(sspi, SUN6I_GBL_CTL_REG, reg);

	/*
	 * Assert CS (note: sun6i_spi_set_cs() drives CS_LEVEL directly without
	 * inverting for active-low devices).
	 */
	sun6i_spi_set_cs(spi, !!(spi->mode & SPI_CS_HIGH));

	if (rx_len > sspi->cfg->fifo_depth && host->dma_rx &&
	    sspi->dma_addr_rx && virt_addr_valid(rx_buf) &&
	    !is_vmalloc_addr(rx_buf) &&
	    rx_len <= dma_get_max_seg_size(host->dma_rx->device->dev))
		use_dma = true;

	if (use_dma) {
		struct dma_async_tx_descriptor *rxdesc;
		u32 trig_level = sspi->cfg->fifo_depth / 2;

		dma_addr = dma_map_single(host->dma_rx->device->dev,
					  rx_buf, rx_len, DMA_FROM_DEVICE);
		if (dma_mapping_error(host->dma_rx->device->dev, dma_addr)) {
			use_dma = false;
		} else if (sun6i_spi_config_rx_dma(sspi,
						   IS_ALIGNED(rx_len, 4) &&
						   IS_ALIGNED(dma_addr, 4))) {
			dma_unmap_single(host->dma_rx->device->dev,
					 dma_addr, rx_len, DMA_FROM_DEVICE);
			use_dma = false;
		} else {
			rxdesc = dmaengine_prep_slave_single(host->dma_rx,
							     dma_addr, rx_len,
							     DMA_DEV_TO_MEM,
							     DMA_PREP_INTERRUPT |
							     DMA_CTRL_ACK);
			if (!rxdesc) {
				dma_unmap_single(host->dma_rx->device->dev,
						 dma_addr, rx_len,
						 DMA_FROM_DEVICE);
				use_dma = false;
			} else {
				reinit_completion(&sspi->dma_rx_done);
				rxdesc->callback = sun6i_spi_dma_rx_cb;
				rxdesc->callback_param = sspi;
				dmaengine_submit(rxdesc);
				dma_async_issue_pending(host->dma_rx);

				reg = SUN6I_FIFO_CTL_RF_DRQ_EN |
				      (trig_level << SUN6I_FIFO_CTL_RF_RDY_TRIG_LEVEL_BITS) |
				      (trig_level << SUN6I_FIFO_CTL_TF_ERQ_TRIG_LEVEL_BITS);
				sun6i_spi_write(sspi, SUN6I_FIFO_CTL_REG, reg);
			}
		}
	}

	if (!use_dma) {
		u32 trig_level = sspi->cfg->fifo_depth / 4 * 3;

		reg = (trig_level << SUN6I_FIFO_CTL_RF_RDY_TRIG_LEVEL_BITS) |
		      (trig_level << SUN6I_FIFO_CTL_TF_ERQ_TRIG_LEVEL_BITS);
		sun6i_spi_write(sspi, SUN6I_FIFO_CTL_REG, reg);
	}

	bcc = FIELD_PREP(SUN6I_BURST_CTL_CNT_STC_MASK, tx_len);
	if (op->data.dir == SPI_MEM_DATA_IN) {
		if (op->data.buswidth == 4)
			bcc |= SUN6I_BURST_CTL_CNT_QUAD_EN;
		else if (op->data.buswidth == 2)
			bcc |= SUN6I_BURST_CTL_CNT_DRM;
	}

	sun6i_spi_write(sspi, SUN6I_BURST_CTL_CNT_REG, bcc);
	sun6i_spi_write(sspi, SUN6I_BURST_CNT_REG, tx_len + rx_len);
	sun6i_spi_write(sspi, SUN6I_XMIT_CNT_REG, tx_len);

	for (i = 0; i < op->cmd.nbytes; i++)
		writeb(op->cmd.opcode >> (8 * (op->cmd.nbytes - i - 1)),
		       sspi->base_addr + SUN6I_TXDATA_REG);
	for (i = 0; i < op->addr.nbytes; i++)
		writeb(op->addr.val >> (8 * (op->addr.nbytes - i - 1)),
		       sspi->base_addr + SUN6I_TXDATA_REG);
	for (i = 0; i < op->dummy.nbytes; i++)
		writeb(0xff, sspi->base_addr + SUN6I_TXDATA_REG);
	if (op->data.dir == SPI_MEM_DATA_OUT && op->data.nbytes)
		writesb(sspi->base_addr + SUN6I_TXDATA_REG,
			op->data.buf.out, op->data.nbytes);

	reg = sun6i_spi_read(sspi, SUN6I_TFR_CTL_REG);
	sun6i_spi_write(sspi, SUN6I_TFR_CTL_REG, reg | SUN6I_TFR_CTL_XCH);

	if (use_dma) {
		unsigned long timeout_ms = max_t(unsigned long, 200UL,
						 DIV_ROUND_UP_ULL(xfer_us, 1000) * 2 + 200);
		unsigned long left;

		left = wait_for_completion_timeout(&sspi->dma_rx_done,
						   msecs_to_jiffies(timeout_ms));
		if (!left) {
			dev_warn(&host->dev, "spi-mem RX DMA timeout\n");
			dmaengine_terminate_sync(host->dma_rx);
			dma_unmap_single(host->dma_rx->device->dev,
					 dma_addr, rx_len, DMA_FROM_DEVICE);
			ret = -ETIMEDOUT;
			goto out_clear;
		}

		dma_unmap_single(host->dma_rx->device->dev,
				 dma_addr, rx_len, DMA_FROM_DEVICE);

		ret = sun6i_spi_wait_tc(sspi, tail_us);
		if (!ret && sun6i_spi_get_rx_fifo_count(sspi)) {
			dev_warn(&host->dev, "spi-mem RX FIFO not empty after DMA\n");
			ret = -EIO;
		}
	} else {
		/*
		 * Small PIO ops fit entirely in FIFO; poll TC to avoid IRQ
		 * overhead. For rare unmapped/vmalloc RX buffers > fifo_depth,
		 * drain the FIFO as bytes arrive.
		 */
		if (rx_len > sspi->cfg->fifo_depth) {
			unsigned long timeout_ms = max_t(unsigned long, 200UL,
							 DIV_ROUND_UP_ULL(xfer_us, 1000) * 2 + 200);
			unsigned long deadline = jiffies + msecs_to_jiffies(timeout_ms);
			u32 rem = rx_len;
			u8 *pos = rx_buf;

			while (rem) {
				u32 cnt = sun6i_spi_get_rx_fifo_count(sspi);

				if (cnt) {
					cnt = min(cnt, rem);
					readsb(sspi->base_addr + SUN6I_RXDATA_REG,
					       pos, cnt);
					pos += cnt;
					rem -= cnt;
				} else if (time_after(jiffies, deadline)) {
					ret = -ETIMEDOUT;
					goto out_clear;
				} else {
					cpu_relax();
				}
			}

			ret = sun6i_spi_wait_tc(sspi, tail_us);
		} else {
			ret = sun6i_spi_wait_tc(sspi, xfer_us);
		}

		if (!ret && rx_len && rx_len <= sspi->cfg->fifo_depth) {
			u32 cnt = sun6i_spi_get_rx_fifo_count(sspi);

			if (cnt < rx_len) {
				ret = -EIO;
			} else {
				readsb(sspi->base_addr + SUN6I_RXDATA_REG,
				       rx_buf, rx_len);
			}
		}
	}

out_clear:
	sun6i_spi_write(sspi, SUN6I_INT_CTL_REG, 0);
	sun6i_spi_write(sspi, SUN6I_INT_STA_REG, ~0);
	sun6i_spi_set_cs(spi, !(spi->mode & SPI_CS_HIGH));

	return ret;
}

static const struct spi_controller_mem_ops sun6i_spi_mem_ops = {
	.supports_op = sun6i_spi_mem_supports_op,
	.adjust_op_size = sun6i_spi_mem_adjust_op_size,
	.exec_op = sun6i_spi_mem_exec_op,
};

static irqreturn_t sun6i_spi_handler(int irq, void *dev_id)
{
	struct sun6i_spi *sspi = dev_id;
	u32 status = sun6i_spi_read(sspi, SUN6I_INT_STA_REG);

	status &= sun6i_spi_read(sspi, SUN6I_INT_CTL_REG);
	if (!status)
		return IRQ_NONE;

	/* Transfer complete */
	if (status & SUN6I_INT_CTL_TC) {
		sun6i_spi_write(sspi, SUN6I_INT_STA_REG, SUN6I_INT_CTL_TC);
		complete(&sspi->done);
		return IRQ_HANDLED;
	}

	/* Receive FIFO 3/4 full */
	if (status & SUN6I_INT_CTL_RF_RDY) {
		sun6i_spi_drain_fifo(sspi);
		/* Only clear the interrupt _after_ draining the FIFO */
		sun6i_spi_write(sspi, SUN6I_INT_STA_REG, SUN6I_INT_CTL_RF_RDY);
		return IRQ_HANDLED;
	}

	/* Transmit FIFO 3/4 empty */
	if (status & SUN6I_INT_CTL_TF_ERQ) {
		sun6i_spi_fill_fifo(sspi);

		if (!sspi->len)
			/* nothing left to transmit */
			sun6i_spi_disable_interrupt(sspi, SUN6I_INT_CTL_TF_ERQ);

		/* Only clear the interrupt _after_ re-seeding the FIFO */
		sun6i_spi_write(sspi, SUN6I_INT_STA_REG, SUN6I_INT_CTL_TF_ERQ);

		return IRQ_HANDLED;
	}

	return IRQ_NONE;
}

static int sun6i_spi_runtime_resume(struct device *dev)
{
	struct spi_controller *host = dev_get_drvdata(dev);
	struct sun6i_spi *sspi = spi_controller_get_devdata(host);
	u32 reg;
	int ret;

	ret = clk_prepare_enable(sspi->hclk);
	if (ret) {
		dev_err(dev, "Couldn't enable AHB clock\n");
		goto out;
	}

	ret = clk_prepare_enable(sspi->mclk);
	if (ret) {
		dev_err(dev, "Couldn't enable module clock\n");
		goto err;
	}

	ret = reset_control_deassert(sspi->rstc);
	if (ret) {
		dev_err(dev, "Couldn't deassert the device from reset\n");
		goto err2;
	}

	reg = SUN6I_GBL_CTL_MASTER | SUN6I_GBL_CTL_TP;
	if (sspi->cfg->has_new_sample_mode)
		reg |= SUN6I_GBL_CTL_MODE_SEL;

	sun6i_spi_write(sspi, SUN6I_GBL_CTL_REG, reg);
	sspi->cur_speed_hz = 0;
	sspi->cur_effective_speed_hz = 0;

	return 0;

err2:
	clk_disable_unprepare(sspi->mclk);
err:
	clk_disable_unprepare(sspi->hclk);
out:
	return ret;
}

static int sun6i_spi_runtime_suspend(struct device *dev)
{
	struct spi_controller *host = dev_get_drvdata(dev);
	struct sun6i_spi *sspi = spi_controller_get_devdata(host);

	reset_control_assert(sspi->rstc);
	clk_disable_unprepare(sspi->mclk);
	clk_disable_unprepare(sspi->hclk);
	sspi->cur_speed_hz = 0;
	sspi->cur_effective_speed_hz = 0;

	return 0;
}

static bool sun6i_spi_can_dma(struct spi_controller *host,
			      struct spi_device *spi,
			      struct spi_transfer *xfer)
{
	struct sun6i_spi *sspi = spi_controller_get_devdata(host);

	/*
	 * If the number of spi words to transfer is less or equal than
	 * the fifo length we can just fill the fifo and wait for a single
	 * irq, so don't bother setting up dma
	 */
	return xfer->len > sspi->cfg->fifo_depth;
}

static int sun6i_spi_probe(struct platform_device *pdev)
{
	struct spi_controller *host;
	struct sun6i_spi *sspi;
	struct resource *mem;
	int ret = 0, irq;

	host = devm_spi_alloc_host(&pdev->dev, sizeof(struct sun6i_spi));
	if (!host) {
		dev_err(&pdev->dev, "Unable to allocate SPI Host\n");
		return -ENOMEM;
	}

	platform_set_drvdata(pdev, host);
	sspi = spi_controller_get_devdata(host);

	sspi->base_addr = devm_platform_get_and_ioremap_resource(pdev, 0, &mem);
	if (IS_ERR(sspi->base_addr))
		return PTR_ERR(sspi->base_addr);

	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return -ENXIO;

	ret = devm_request_irq(&pdev->dev, irq, sun6i_spi_handler,
			       0, "sun6i-spi", sspi);
	if (ret) {
		dev_err(&pdev->dev, "Cannot request IRQ\n");
		return ret;
	}

	sspi->host = host;
	sspi->cfg = of_device_get_match_data(&pdev->dev);

	host->max_speed_hz = 100 * 1000 * 1000;
	host->min_speed_hz = 3 * 1000;
	host->use_gpio_descriptors = true;
	host->set_cs = sun6i_spi_set_cs;
	host->transfer_one = sun6i_spi_transfer_one;
	host->num_chipselect = 4;
	host->mode_bits = SPI_CPOL | SPI_CPHA | SPI_CS_HIGH | SPI_LSB_FIRST |
			  sspi->cfg->mode_bits;
	host->bits_per_word_mask = SPI_BPW_MASK(8);
	host->auto_runtime_pm = true;
	host->max_transfer_size = sun6i_spi_max_transfer_size;

	sspi->hclk = devm_clk_get(&pdev->dev, "ahb");
	if (IS_ERR(sspi->hclk)) {
		dev_err(&pdev->dev, "Unable to acquire AHB clock\n");
		return PTR_ERR(sspi->hclk);
	}

	sspi->mclk = devm_clk_get(&pdev->dev, "mod");
	if (IS_ERR(sspi->mclk)) {
		dev_err(&pdev->dev, "Unable to acquire module clock\n");
		return PTR_ERR(sspi->mclk);
	}

	init_completion(&sspi->done);
	init_completion(&sspi->dma_rx_done);

	sspi->rstc = devm_reset_control_get_exclusive(&pdev->dev, NULL);
	if (IS_ERR(sspi->rstc)) {
		dev_err(&pdev->dev, "Couldn't get reset controller\n");
		return PTR_ERR(sspi->rstc);
	}

	host->dma_tx = dma_request_chan(&pdev->dev, "tx");
	if (IS_ERR(host->dma_tx)) {
		/* Check tx to see if we need defer probing driver */
		if (PTR_ERR(host->dma_tx) == -EPROBE_DEFER)
			return -EPROBE_DEFER;
		dev_warn(&pdev->dev, "Failed to request TX DMA channel\n");
		host->dma_tx = NULL;
	}

	host->dma_rx = dma_request_chan(&pdev->dev, "rx");
	if (IS_ERR(host->dma_rx)) {
		if (PTR_ERR(host->dma_rx) == -EPROBE_DEFER) {
			ret = -EPROBE_DEFER;
			goto err_free_dma_tx;
		}
		dev_warn(&pdev->dev, "Failed to request RX DMA channel\n");
		host->dma_rx = NULL;
	}

	if (host->dma_tx && host->dma_rx) {
		sspi->dma_addr_tx = mem->start + SUN6I_TXDATA_REG;
		sspi->dma_addr_rx = mem->start + SUN6I_RXDATA_REG;
		host->can_dma = sun6i_spi_can_dma;
	}

	/*
	 * This wake-up/shutdown pattern is to be able to have the
	 * device woken up, even if runtime_pm is disabled
	 */
	ret = sun6i_spi_runtime_resume(&pdev->dev);
	if (ret) {
		dev_err(&pdev->dev, "Couldn't resume the device\n");
		goto err_free_dma_rx;
	}

	if (sspi->cfg->has_mem_ops)
		host->mem_ops = &sun6i_spi_mem_ops;

	pm_runtime_set_autosuspend_delay(&pdev->dev, SUN6I_AUTOSUSPEND_TIMEOUT);
	pm_runtime_use_autosuspend(&pdev->dev);
	pm_runtime_set_active(&pdev->dev);
	pm_runtime_enable(&pdev->dev);

	ret = spi_register_controller(host);
	if (ret) {
		dev_err(&pdev->dev, "cannot register SPI host\n");
		goto err_pm_disable;
	}

	return 0;

err_pm_disable:
	pm_runtime_disable(&pdev->dev);
	sun6i_spi_runtime_suspend(&pdev->dev);
err_free_dma_rx:
	if (host->dma_rx)
		dma_release_channel(host->dma_rx);
err_free_dma_tx:
	if (host->dma_tx)
		dma_release_channel(host->dma_tx);

	return ret;
}

static void sun6i_spi_remove(struct platform_device *pdev)
{
	struct spi_controller *host = platform_get_drvdata(pdev);

	spi_unregister_controller(host);

	pm_runtime_force_suspend(&pdev->dev);

	if (host->dma_tx)
		dma_release_channel(host->dma_tx);
	if (host->dma_rx)
		dma_release_channel(host->dma_rx);
}

static const struct sun6i_spi_cfg sun6i_a31_spi_cfg = {
	.fifo_depth	= SUN6I_FIFO_DEPTH,
	.has_clk_ctl	= true,
};

static const struct sun6i_spi_cfg sun8i_h3_spi_cfg = {
	.fifo_depth	= SUN8I_FIFO_DEPTH,
	.has_clk_ctl	= true,
};

static const struct sun6i_spi_cfg sun8i_t153_spi_cfg = {
	.fifo_depth		= SUN6I_FIFO_DEPTH,
	.mode_bits		= SPI_RX_DUAL | SPI_TX_DUAL | SPI_RX_QUAD | SPI_TX_QUAD,
	.has_new_sample_mode	= true,
	.has_rx_dma_4byte	= true,
	.has_mem_ops		= true,
};

static const struct sun6i_spi_cfg sun50i_r329_spi_cfg = {
	.fifo_depth	= SUN8I_FIFO_DEPTH,
	.mode_bits	= SPI_RX_DUAL | SPI_TX_DUAL | SPI_RX_QUAD | SPI_TX_QUAD,
};

static const struct of_device_id sun6i_spi_match[] = {
	{ .compatible = "allwinner,sun6i-a31-spi", .data = &sun6i_a31_spi_cfg },
	{ .compatible = "allwinner,sun8i-h3-spi",  .data = &sun8i_h3_spi_cfg },
	{ .compatible = "allwinner,sun8i-t153-spi", .data = &sun8i_t153_spi_cfg },
	{ .compatible = "allwinner,sun50i-r329-spi", .data = &sun50i_r329_spi_cfg },
	/*
	 * A523's SPI controller has a combined RX buffer + FIFO counter
	 * at offset 0x400, instead of split buffer count in FIFO status
	 * register. But in practice we only care about the FIFO level.
	 */
	{ .compatible = "allwinner,sun55i-a523-spi", .data = &sun50i_r329_spi_cfg },
	{}
};
MODULE_DEVICE_TABLE(of, sun6i_spi_match);

static const struct dev_pm_ops sun6i_spi_pm_ops = {
	.runtime_resume		= sun6i_spi_runtime_resume,
	.runtime_suspend	= sun6i_spi_runtime_suspend,
};

static struct platform_driver sun6i_spi_driver = {
	.probe	= sun6i_spi_probe,
	.remove = sun6i_spi_remove,
	.driver	= {
		.name		= "sun6i-spi",
		.of_match_table	= sun6i_spi_match,
		.pm		= &sun6i_spi_pm_ops,
	},
};
module_platform_driver(sun6i_spi_driver);

MODULE_AUTHOR("Pan Nan <pannan@allwinnertech.com>");
MODULE_AUTHOR("Maxime Ripard <maxime.ripard@free-electrons.com>");
MODULE_DESCRIPTION("Allwinner A31 SPI controller driver");
MODULE_LICENSE("GPL");
