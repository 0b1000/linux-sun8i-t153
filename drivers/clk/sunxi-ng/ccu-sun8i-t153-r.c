// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2024 Allwinner Technology Co., Ltd.
 */

#include <linux/clk-provider.h>
#include <linux/module.h>
#include <linux/platform_device.h>

#include "ccu_common.h"
#include "ccu_reset.h"

#include "ccu_div.h"
#include "ccu_gate.h"

#include "ccu-sun8i-t153-r.h"

static const struct clk_parent_data ahbs_clk_parents[] = {
	{ .name = "osc24M" },
	{ .name = "osc32k" },
	{ .name = "iosc" },
	/* TODO: unspecified divider parent in vendor SDK and mainline */
	{ .fw_name = "pll-peri-div" },
	{ .name = "pll-peri0-200m" },
};

static SUNXI_CCU_M_DATA_WITH_MUX(ahbs_clk, "ahbs-clk", ahbs_clk_parents,
				 0x0000, 0, 5, 24, 3, CLK_IS_CRITICAL);

static const struct clk_parent_data apbs0_parents[] = {
	{ .name = "osc24M" },
	{ .name = "osc32k" },
	{ .name = "iosc" },
	/* TODO: unspecified divider parent in vendor SDK and mainline */
	{ .fw_name = "pll-peri-div" },
};

static SUNXI_CCU_M_DATA_WITH_MUX(apbs0_clk, "apbs0", apbs0_parents,
				 0x000c, 0, 5, 24, 3, CLK_IS_CRITICAL);

static const struct clk_parent_data apbs1_parents[] = {
	{ .name = "osc24M" },
	{ .name = "osc32k" },
	{ .name = "iosc" },
	/* TODO: unspecified divider parent in vendor SDK and mainline */
	{ .fw_name = "pll-peri-div" },
};

static SUNXI_CCU_M_DATA_WITH_MUX(apbs1_clk, "apbs1", apbs1_parents,
				 0x0010, 0, 5, 24, 3, CLK_IS_CRITICAL);

static SUNXI_CCU_GATE(twd_bus_clk, "twd-bus", "osc24M", 0x012c, BIT(0),
		      CLK_IS_CRITICAL);
static SUNXI_CCU_GATE(rtc_bus_clk, "rtc-bus", "osc24M", 0x020c, BIT(0), 0);
static SUNXI_CCU_GATE(cpuidle_bus_clk, "cpuidle-bus", "osc24M", 0x022c, BIT(0),
		      CLK_IS_CRITICAL);

static const struct ccu_reset_map sun8i_t153_r_ccu_resets[] = {
	[RST_BUS_RTC]		= { 0x020c, BIT(16) },
	[RST_BUS_CPUIDLE]	= { 0x022c, BIT(16) },
};

static struct clk_hw_onecell_data sun8i_t153_r_hw_clks = {
	.hws	= {
		[CLK_AHBS]		= &ahbs_clk.common.hw,
		[CLK_APBS0]		= &apbs0_clk.common.hw,
		[CLK_APBS1]		= &apbs1_clk.common.hw,
		[CLK_BUS_TWD]		= &twd_bus_clk.common.hw,
		[CLK_BUS_RTC]		= &rtc_bus_clk.common.hw,
		[CLK_BUS_CPUIDLE]	= &cpuidle_bus_clk.common.hw,
	},
	.num = CLK_NUMBER,
};

static struct ccu_common *sun8i_t153_r_ccu_clks[] = {
	&ahbs_clk.common,
	&apbs0_clk.common,
	&apbs1_clk.common,
	&twd_bus_clk.common,
	&rtc_bus_clk.common,
	&cpuidle_bus_clk.common,
};

static const struct sunxi_ccu_desc sun8i_t153_r_ccu_desc = {
	.ccu_clks	= sun8i_t153_r_ccu_clks,
	.num_ccu_clks	= ARRAY_SIZE(sun8i_t153_r_ccu_clks),

	.hw_clks	= &sun8i_t153_r_hw_clks,

	.resets		= sun8i_t153_r_ccu_resets,
	.num_resets	= ARRAY_SIZE(sun8i_t153_r_ccu_resets),
};

static int sun8i_t153_r_ccu_probe(struct platform_device *pdev)
{
	void __iomem *reg;

	reg = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(reg))
		return PTR_ERR(reg);

	return devm_sunxi_ccu_probe(&pdev->dev, reg, &sun8i_t153_r_ccu_desc);
}

static const struct of_device_id sun8i_t153_r_ccu_ids[] = {
	{ .compatible = "allwinner,sun8i-t153-r-ccu" },
	{ }
};
MODULE_DEVICE_TABLE(of, sun8i_t153_r_ccu_ids);

static struct platform_driver sun8i_t153_r_ccu_driver = {
	.probe	= sun8i_t153_r_ccu_probe,
	.driver	= {
		.name			= "sun8i-t153-r-ccu",
		.suppress_bind_attrs	= true,
		.of_match_table		= sun8i_t153_r_ccu_ids,
	},
};
module_platform_driver(sun8i_t153_r_ccu_driver);

MODULE_IMPORT_NS("SUNXI_CCU");
MODULE_DESCRIPTION("Support for the Allwinner sun8i-t153 PRCM CCU");
MODULE_LICENSE("GPL");
