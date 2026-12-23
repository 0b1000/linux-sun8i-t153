// SPDX-License-Identifier: GPL-2.0-only
/*
 * Allwinner T153 (sun8i-t153) E907 RISC-V Remote Processor driver
 */

#include <linux/clk.h>
#include <linux/err.h>
#include <linux/io.h>
#include <linux/kfifo.h>
#include <linux/limits.h>
#include <linux/mailbox_client.h>
#include <linux/mailbox_controller.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/platform_device.h>
#include <linux/remoteproc.h>
#include <linux/reset.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>

#include "remoteproc_internal.h"

#define SUN8I_T153_RV_CFG_STA_ADD_REG	0x0204

struct sun8i_t153_rproc {
	struct rproc *rproc;
	void __iomem *cfg_base;
	struct clk *cfg_clk;
	struct clk *core_clk;
	struct clk *ts_clk;
	struct clk *axi_clk;
	struct reset_control *cfg_rst;
	struct reset_control *sys_rst;
	struct reset_control *core_rst;
	struct mbox_client mbox_client;
	struct mbox_chan *tx_chan;
	struct mbox_chan *rx_chan;
	spinlock_t tx_lock; /* guards tx_msgs and tx_idx */
	u32 tx_msgs[MBOX_TX_QUEUE_LEN];
	unsigned int tx_idx;
	struct work_struct vq_work;
	DECLARE_KFIFO(rx_fifo, u32, 16);
	spinlock_t rx_lock; /* guards rx_fifo */
	bool running;
};

static int sun8i_t153_rproc_mem_alloc(struct rproc *rproc,
				      struct rproc_mem_entry *mem)
{
	struct device *dev = &rproc->dev;
	void *va;

	va = memremap(mem->dma, mem->len, MEMREMAP_WC);
	if (!va) {
		dev_err(dev, "Unable to map memory region: %pa+%zx\n",
			&mem->dma, mem->len);
		return -ENOMEM;
	}

	mem->va = va;

	return 0;
}

static int sun8i_t153_rproc_mem_release(struct rproc *rproc,
					struct rproc_mem_entry *mem)
{
	memunmap(mem->va);

	return 0;
}

static int sun8i_t153_rproc_prepare(struct rproc *rproc)
{
	struct device *dev = rproc->dev.parent;
	struct device_node *np = dev->of_node;
	struct of_phandle_iterator it;
	struct rproc_mem_entry *mem;
	struct reserved_mem *rmem;
	int index = 0;

	of_phandle_iterator_init(&it, np, "memory-region", NULL, 0);
	while (of_phandle_iterator_next(&it) == 0) {
		rmem = of_reserved_mem_lookup(it.node);
		if (!rmem) {
			of_node_put(it.node);
			dev_err(dev, "unable to acquire memory-region\n");
			return -EINVAL;
		}

		if (rmem->base > U32_MAX || rmem->size > U32_MAX - rmem->base) {
			of_node_put(it.node);
			return -EINVAL;
		}

		if (of_node_name_eq(it.node, "vdev0buffer")) {
			mem = rproc_of_resm_mem_entry_init(dev, index,
							   rmem->size,
							   rmem->base,
							   it.node->name);
		} else {
			mem = rproc_mem_entry_init(dev, NULL, rmem->base,
						   rmem->size, rmem->base,
						   sun8i_t153_rproc_mem_alloc,
						   sun8i_t153_rproc_mem_release,
						   it.node->name);
		}

		if (!mem) {
			of_node_put(it.node);
			return -ENOMEM;
		}

		rproc_add_carveout(rproc, mem);
		index++;
	}

	return 0;
}

static int sun8i_t153_rproc_parse_fw(struct rproc *rproc,
				     const struct firmware *fw)
{
	int ret;

	ret = rproc_elf_load_rsc_table(rproc, fw);
	if (ret == -EINVAL) {
		dev_info(&rproc->dev, "No resource table in ELF\n");
		return 0;
	}

	return ret;
}

static int sun8i_t153_rproc_start(struct rproc *rproc)
{
	struct sun8i_t153_rproc *priv = rproc->priv;
	unsigned long flags;
	int ret;

	if (rproc->bootaddr > U32_MAX) {
		dev_err(&rproc->dev, "boot address %#llx exceeds 32-bit range\n",
			(unsigned long long)rproc->bootaddr);
		return -EINVAL;
	}

	ret = reset_control_deassert(priv->cfg_rst);
	if (ret)
		return ret;

	ret = clk_prepare_enable(priv->cfg_clk);
	if (ret)
		goto err_cfg_rst;

	writel(lower_32_bits(rproc->bootaddr),
	       priv->cfg_base + SUN8I_T153_RV_CFG_STA_ADD_REG);

	ret = clk_prepare_enable(priv->axi_clk);
	if (ret)
		goto err_cfg_clk;

	ret = clk_prepare_enable(priv->core_clk);
	if (ret)
		goto err_axi_clk;

	ret = clk_prepare_enable(priv->ts_clk);
	if (ret)
		goto err_core_clk;

	ret = reset_control_deassert(priv->sys_rst);
	if (ret)
		goto err_ts_clk;

	spin_lock_irqsave(&priv->rx_lock, flags);
	priv->running = true;
	spin_unlock_irqrestore(&priv->rx_lock, flags);

	ret = reset_control_deassert(priv->core_rst);
	if (ret)
		goto err_sys_rst;

	return 0;

err_sys_rst:
	spin_lock_irqsave(&priv->rx_lock, flags);
	priv->running = false;
	kfifo_reset(&priv->rx_fifo);
	spin_unlock_irqrestore(&priv->rx_lock, flags);
	cancel_work_sync(&priv->vq_work);
	reset_control_assert(priv->sys_rst);
err_ts_clk:
	clk_disable_unprepare(priv->ts_clk);
err_core_clk:
	clk_disable_unprepare(priv->core_clk);
err_axi_clk:
	clk_disable_unprepare(priv->axi_clk);
err_cfg_clk:
	clk_disable_unprepare(priv->cfg_clk);
err_cfg_rst:
	reset_control_assert(priv->cfg_rst);

	return ret;
}

static int sun8i_t153_rproc_stop(struct rproc *rproc)
{
	struct sun8i_t153_rproc *priv = rproc->priv;
	unsigned long flags;

	spin_lock_irqsave(&priv->rx_lock, flags);
	priv->running = false;
	kfifo_reset(&priv->rx_fifo);
	spin_unlock_irqrestore(&priv->rx_lock, flags);
	cancel_work_sync(&priv->vq_work);
	reset_control_assert(priv->core_rst);
	reset_control_assert(priv->sys_rst);
	clk_disable_unprepare(priv->ts_clk);
	clk_disable_unprepare(priv->core_clk);
	clk_disable_unprepare(priv->axi_clk);
	clk_disable_unprepare(priv->cfg_clk);
	reset_control_assert(priv->cfg_rst);

	return 0;
}

static void sun8i_t153_rproc_kick(struct rproc *rproc, int vqid)
{
	struct sun8i_t153_rproc *priv = rproc->priv;
	unsigned long flags;
	u32 *msg;
	int ret;

	if (!priv->tx_chan)
		return;

	spin_lock_irqsave(&priv->tx_lock, flags);
	msg = &priv->tx_msgs[priv->tx_idx];
	*msg = vqid;
	ret = mbox_send_message(priv->tx_chan, msg);
	if (ret >= 0)
		priv->tx_idx = (priv->tx_idx + 1) % MBOX_TX_QUEUE_LEN;
	spin_unlock_irqrestore(&priv->tx_lock, flags);

	if (ret < 0)
		dev_err(&rproc->dev, "failed to kick vqid %d: %d\n", vqid, ret);
}

static void sun8i_t153_rproc_vq_work(struct work_struct *work)
{
	struct sun8i_t153_rproc *priv =
		container_of(work, struct sun8i_t153_rproc, vq_work);
	unsigned long flags;
	u32 msg;

	while (true) {
		spin_lock_irqsave(&priv->rx_lock, flags);
		if (!kfifo_get(&priv->rx_fifo, &msg)) {
			spin_unlock_irqrestore(&priv->rx_lock, flags);
			break;
		}
		spin_unlock_irqrestore(&priv->rx_lock, flags);

		if (rproc_vq_interrupt(priv->rproc, msg) == IRQ_NONE)
			dev_dbg(&priv->rproc->dev,
				"no message found in vqid %u\n", msg);
	}
}

static void sun8i_t153_rproc_rx_callback(struct mbox_client *cl, void *msg)
{
	struct sun8i_t153_rproc *priv =
		container_of(cl, struct sun8i_t153_rproc, mbox_client);
	unsigned long flags;
	u32 vqid;

	if (!msg)
		return;

	vqid = *(u32 *)msg;
	spin_lock_irqsave(&priv->rx_lock, flags);
	if (priv->running) {
		if (!kfifo_put(&priv->rx_fifo, vqid))
			dev_warn_ratelimited(&priv->rproc->dev,
					     "rx_fifo full, dropping message %u\n",
					     vqid);
		schedule_work(&priv->vq_work);
	}
	spin_unlock_irqrestore(&priv->rx_lock, flags);
}

static const struct rproc_ops sun8i_t153_rproc_ops = {
	.prepare	= sun8i_t153_rproc_prepare,
	.start		= sun8i_t153_rproc_start,
	.stop		= sun8i_t153_rproc_stop,
	.kick		= sun8i_t153_rproc_kick,
	.load		= rproc_elf_load_segments,
	.parse_fw	= sun8i_t153_rproc_parse_fw,
	.find_loaded_rsc_table = rproc_elf_find_loaded_rsc_table,
	.sanity_check	= rproc_elf_sanity_check,
	.get_boot_addr	= rproc_elf_get_boot_addr,
};

static int sun8i_t153_rproc_request_mbox(struct device *dev,
					 struct sun8i_t153_rproc *priv)
{
	priv->mbox_client.dev = dev;
	priv->mbox_client.tx_block = false;
	priv->mbox_client.knows_txdone = false;
	priv->mbox_client.rx_callback = sun8i_t153_rproc_rx_callback;

	priv->tx_chan = mbox_request_channel_byname(&priv->mbox_client, "tx");
	if (IS_ERR(priv->tx_chan)) {
		int err = PTR_ERR(priv->tx_chan);

		priv->tx_chan = NULL;
		if (err != -ENOENT)
			return err;
	}

	priv->rx_chan = mbox_request_channel_byname(&priv->mbox_client, "rx");
	if (IS_ERR(priv->rx_chan)) {
		int err = PTR_ERR(priv->rx_chan);

		priv->rx_chan = NULL;
		if (err != -ENOENT) {
			if (priv->tx_chan) {
				mbox_free_channel(priv->tx_chan);
				priv->tx_chan = NULL;
			}
			return err;
		}
	}

	return 0;
}

static void sun8i_t153_rproc_free_mbox(void *data)
{
	struct sun8i_t153_rproc *priv = data;

	if (priv->tx_chan)
		mbox_free_channel(priv->tx_chan);
	if (priv->rx_chan)
		mbox_free_channel(priv->rx_chan);
	cancel_work_sync(&priv->vq_work);
}

static int sun8i_t153_rproc_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct sun8i_t153_rproc *priv;
	const char *fw_name = NULL;
	struct rproc *rproc;
	int ret;

	of_property_read_string(dev->of_node, "firmware-name", &fw_name);

	rproc = devm_rproc_alloc(dev, dev_name(dev), &sun8i_t153_rproc_ops,
				 fw_name, sizeof(*priv));
	if (!rproc)
		return -ENOMEM;

	/*
	 * Defer startup to userspace so firmware loading waits for rootfs mount
	 * and avoids clk_disable_unused() gating E907-owned peripheral clocks.
	 */
	rproc->auto_boot = false;

	priv = rproc->priv;
	priv->rproc = rproc;
	INIT_KFIFO(priv->rx_fifo);
	spin_lock_init(&priv->rx_lock);
	spin_lock_init(&priv->tx_lock);
	INIT_WORK(&priv->vq_work, sun8i_t153_rproc_vq_work);

	priv->cfg_base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(priv->cfg_base))
		return PTR_ERR(priv->cfg_base);

	priv->cfg_clk = devm_clk_get(dev, "cfg");
	if (IS_ERR(priv->cfg_clk))
		return dev_err_probe(dev, PTR_ERR(priv->cfg_clk),
				     "failed to get cfg clock\n");

	priv->core_clk = devm_clk_get(dev, "core");
	if (IS_ERR(priv->core_clk))
		return dev_err_probe(dev, PTR_ERR(priv->core_clk),
				     "failed to get core clock\n");

	priv->ts_clk = devm_clk_get(dev, "ts");
	if (IS_ERR(priv->ts_clk))
		return dev_err_probe(dev, PTR_ERR(priv->ts_clk),
				     "failed to get ts clock\n");

	priv->axi_clk = devm_clk_get(dev, "axi");
	if (IS_ERR(priv->axi_clk))
		return dev_err_probe(dev, PTR_ERR(priv->axi_clk),
				     "failed to get axi clock\n");

	priv->cfg_rst = devm_reset_control_get_exclusive(dev, "cfg");
	if (IS_ERR(priv->cfg_rst))
		return dev_err_probe(dev, PTR_ERR(priv->cfg_rst),
				     "failed to get cfg reset\n");

	priv->sys_rst = devm_reset_control_get_exclusive(dev, "sys");
	if (IS_ERR(priv->sys_rst))
		return dev_err_probe(dev, PTR_ERR(priv->sys_rst),
				     "failed to get sys reset\n");

	priv->core_rst = devm_reset_control_get_exclusive(dev, "core");
	if (IS_ERR(priv->core_rst))
		return dev_err_probe(dev, PTR_ERR(priv->core_rst),
				     "failed to get core reset\n");

	ret = sun8i_t153_rproc_request_mbox(dev, priv);
	if (ret)
		return ret;

	ret = devm_add_action_or_reset(dev, sun8i_t153_rproc_free_mbox, priv);
	if (ret)
		return ret;

	return devm_rproc_add(dev, rproc);
}

static const struct of_device_id sun8i_t153_rproc_of_match[] = {
	{ .compatible = "allwinner,sun8i-t153-rproc" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, sun8i_t153_rproc_of_match);

static struct platform_driver sun8i_t153_rproc_driver = {
	.probe = sun8i_t153_rproc_probe,
	.driver = {
		.name = "sun8i-t153-rproc",
		.of_match_table = sun8i_t153_rproc_of_match,
	},
};
module_platform_driver(sun8i_t153_rproc_driver);

MODULE_DESCRIPTION("Allwinner T153 E907 RISC-V Remote Processor driver");
MODULE_LICENSE("GPL");
