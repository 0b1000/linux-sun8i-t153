/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2024 Allwinner Technology Co., Ltd.
 */

#ifndef _CCU_SUN8I_T153_H_
#define _CCU_SUN8I_T153_H_

#include <dt-bindings/clock/sun8i-t153-ccu.h>
#include <dt-bindings/reset/sun8i-t153-ccu.h>

#define SUN8I_T153_PLL_EN			BIT(31)
#define SUN8I_T153_PLL_LOCK_EN			BIT(29)

#define SUN8I_T153_AHB_GATE_EN_REG		0x05c0
#define SUN8I_T153_AHB_MONITOR_ENABLE		BIT(31)
#define SUN8I_T153_SD_MONITOR_ENABLE		BIT(29)

/* AHB master auto-gating; MCU_SYS_AHB (BIT(12)) intentionally kept off */
#define SUN8I_T153_AHB_MST_CLK_AUTO_GATE_EN_REG	0x05f0
#define SUN8I_T153_AHB_MST_CLK_AUTO_GATE_EN_VAL \
	(BIT(22) | /* SPIF */ \
	 BIT(16) | /* USB2P0_SYS */ \
	 BIT(15) | /* GMAC2 */ \
	 BIT(14) | /* GMAC1 */ \
	 BIT(13) | /* GMAC0 */ \
	 BIT(8)  | /* SMHC3 */ \
	 BIT(7)  | /* SMHC2 */ \
	 BIT(6)  | /* SMHC1 */ \
	 BIT(5)  | /* SMHC0 */ \
	 BIT(3)  | /* VIDEO_OUT0 */ \
	 BIT(2))   /* VIDEO_IN */

#define SUN8I_T153_MBUS_MST_CLK_AUTO_GATE_EN_REG 0x05f4
#define SUN8I_T153_MBUS_MST_CLK_AUTO_GATE_EN_VAL \
	(BIT(29) | /* DMA1 */ \
	 BIT(28) | /* DMA0 */ \
	 BIT(27) | /* LBC */ \
	 BIT(23) | /* VIDEO_OUT0 */ \
	 BIT(21) | /* MCU_SYS */ \
	 BIT(20) | /* VIDEO_IN */ \
	 BIT(19) | /* CAN */ \
	 BIT(18) | /* CE_SYS */ \
	 BIT(14) | /* GMAC2 */ \
	 BIT(13) | /* GMAC1 */ \
	 BIT(12) | /* GMAC0 */ \
	 BIT(11))  /* GMAC */

/* PLL output gate sw_cfg (upper half) and auto-gate enable (lower half) */
#define SUN8I_T153_PLL_PERI0_GATE_EN_REG	0x1908
#define SUN8I_T153_PLL_PERI0_GATE_EN_VAL	(GENMASK(27, 16) | GENMASK(11, 0))
#define SUN8I_T153_PLL_PERI1_GATE_EN_REG	0x190c
#define SUN8I_T153_PLL_PERI1_GATE_EN_VAL	(GENMASK(28, 16) | GENMASK(12, 0))
#define SUN8I_T153_PLL_VIDEO_GATE_EN_REG	0x1910
#define SUN8I_T153_PLL_VIDEO_GATE_EN_VAL \
	(BIT(20) | BIT(16) | /* VIDEO0 3x/4x sw_cfg */ \
	 BIT(4)  | BIT(0))   /* VIDEO0 3x/4x auto-gate */
#define SUN8I_T153_PLL_AUDIO_GATE_EN_REG	0x191c
#define SUN8I_T153_PLL_AUDIO_GATE_EN_VAL \
	(BIT(16) | /* AUDIO0 sw_cfg */ \
	 BIT(0))   /* AUDIO0 auto-gate */

#define CLK_NUMBER				(CLK_MBUS_CAN_GATE + 1)

#endif /* _CCU_SUN8I_T153_H_ */
