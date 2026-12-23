// SPDX-License-Identifier: GPL-2.0
/*
 * Allwinner T153 SoC R-PIO (RTC) pinctrl driver.
 *
 * Copyright (C) 2024 Allwinner Technology Co., Ltd.
 */

#include <linux/module.h>
#include <linux/of.h>
#include <linux/pinctrl/pinctrl.h>
#include <linux/platform_device.h>

#include "pinctrl-sunxi.h"

static const struct sunxi_desc_pin sun8i_t153_r_pins[] = {
	SUNXI_PIN(SUNXI_PINCTRL_PIN(W, 0),
		  SUNXI_FUNCTION(0x0, "gpio_in"),
		  SUNXI_FUNCTION(0x1, "gpio_out"),
		  SUNXI_FUNCTION(0x2, "nmi"),
		  SUNXI_FUNCTION_IRQ_BANK(0xe, 0, 0)),
	SUNXI_PIN(SUNXI_PINCTRL_PIN(W, 1),
		  SUNXI_FUNCTION(0x0, "gpio_in"),
		  SUNXI_FUNCTION(0x1, "gpio_out"),
		  SUNXI_FUNCTION(0x2, "pwr_irq0"),
		  SUNXI_FUNCTION_IRQ_BANK(0xe, 0, 1)),
	SUNXI_PIN(SUNXI_PINCTRL_PIN(W, 2),
		  SUNXI_FUNCTION(0x0, "gpio_in"),
		  SUNXI_FUNCTION(0x1, "gpio_out"),
		  SUNXI_FUNCTION(0x2, "pwr_irq1"),
		  SUNXI_FUNCTION_IRQ_BANK(0xe, 0, 2)),
	SUNXI_PIN(SUNXI_PINCTRL_PIN(W, 3),
		  SUNXI_FUNCTION(0x0, "gpio_in"),
		  SUNXI_FUNCTION(0x1, "gpio_out"),
		  SUNXI_FUNCTION(0x2, "pwr_irq2"),
		  SUNXI_FUNCTION_IRQ_BANK(0xe, 0, 3)),
	SUNXI_PIN(SUNXI_PINCTRL_PIN(W, 4),
		  SUNXI_FUNCTION(0x0, "gpio_in"),
		  SUNXI_FUNCTION(0x1, "gpio_out"),
		  SUNXI_FUNCTION(0x2, "pwr_irq3"),
		  SUNXI_FUNCTION_IRQ_BANK(0xe, 0, 4)),
	SUNXI_PIN(SUNXI_PINCTRL_PIN(W, 5),
		  SUNXI_FUNCTION(0x0, "gpio_in"),
		  SUNXI_FUNCTION(0x1, "gpio_out"),
		  SUNXI_FUNCTION(0x2, "pwr_irq4"),
		  SUNXI_FUNCTION_IRQ_BANK(0xe, 0, 5)),
};

static const unsigned int sun8i_t153_r_irq_bank_map[] = { 0 };

static const struct sunxi_pinctrl_desc sun8i_t153_r_pinctrl_data = {
	.pins = sun8i_t153_r_pins,
	.npins = ARRAY_SIZE(sun8i_t153_r_pins),
	.irq_banks = ARRAY_SIZE(sun8i_t153_r_irq_bank_map),
	.irq_bank_map = sun8i_t153_r_irq_bank_map,
	.pin_base = PW_BASE,
};

static int sun8i_t153_r_pinctrl_probe(struct platform_device *pdev)
{
	return sunxi_pinctrl_init_with_flags(pdev, &sun8i_t153_r_pinctrl_data,
					     SUNXI_PINCTRL_RTC_REG_LAYOUT);
}

static const struct of_device_id sun8i_t153_r_pinctrl_match[] = {
	{ .compatible = "allwinner,sun8i-t153-r-pinctrl", },
	{}
};

static struct platform_driver sun8i_t153_r_pinctrl_driver = {
	.probe	= sun8i_t153_r_pinctrl_probe,
	.driver	= {
		.name		= "sun8i-t153-r-pinctrl",
		.of_match_table	= sun8i_t153_r_pinctrl_match,
	},
};
builtin_platform_driver(sun8i_t153_r_pinctrl_driver);
