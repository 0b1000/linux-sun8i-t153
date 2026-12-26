// SPDX-License-Identifier: GPL-2.0-only
/*
 * Allwinner T153 MIPI DSI / LVDS Combo PHY and DISPLL driver
 *
 * Copyright (C) 2026 Allwinner Technology Co., Ltd.
 */

#include <linux/bitfield.h>
#include <linux/bitops.h>
#include <linux/clk-provider.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/math64.h>
#include <linux/minmax.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/phy/phy-mipi-dphy.h>
#include <linux/phy/phy.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/reset.h>

#include <dt-bindings/clock/sun8i-t153-dsi-combophy.h>

/* Standard D-PHY registers */
#define DPHY_GCTL_REG			0x00
#define DPHY_GCTL_MODULE_EN			BIT(0)
#define DPHY_GCTL_LANE_NUM_MASK			GENMASK(5, 4)

#define DPHY_TX_CTL_REG			0x04
#define DPHY_TX_CTL_HSTX_CLK_CONT		BIT(28)

#define DPHY_TX_TIME0_REG		0x10
#define DPHY_TX_TIME0_LPX_MASK			GENMASK(7, 0)
#define DPHY_TX_TIME0_DTERM_MASK		GENMASK(15, 8)
#define DPHY_TX_TIME0_HS_PRE_MASK		GENMASK(23, 16)
#define DPHY_TX_TIME0_HS_TRAIL_MASK		GENMASK(31, 24)
#define DPHY_TX_TIME0_CFG_MASK			(DPHY_TX_TIME0_LPX_MASK | \
						 DPHY_TX_TIME0_HS_PRE_MASK | \
						 DPHY_TX_TIME0_HS_TRAIL_MASK)

#define DPHY_TX_TIME1_REG		0x14
#define DPHY_TX_TIME1_CK_PREP_MASK		GENMASK(7, 0)
#define DPHY_TX_TIME1_CK_ZERO_MASK		GENMASK(15, 8)
#define DPHY_TX_TIME1_CK_PRE_MASK		GENMASK(23, 16)
#define DPHY_TX_TIME1_CK_POST_MASK		GENMASK(31, 24)

#define DPHY_TX_TIME2_REG		0x18
#define DPHY_TX_TIME2_CK_TRAIL_MASK		GENMASK(7, 0)
#define DPHY_TX_TIME2_HS_DLY_MASK		GENMASK(23, 8)
#define DPHY_TX_TIME2_HS_DLY_MODE		BIT(28)

#define DPHY_TX_TIME3_REG		0x1c
#define DPHY_TX_TIME3_LPTX_ULPS_EXIT_MASK	GENMASK(19, 0)

#define DPHY_TX_TIME4_REG		0x20
#define DPHY_TX_TIME4_HSTX_ANA0_MASK		GENMASK(7, 0)
#define DPHY_TX_TIME4_HSTX_ANA1_MASK		GENMASK(15, 8)

#define DPHY_ANA0_REG			0x4c
#define DPHY_ANA0_LPTX_SETR_MASK		GENMASK(2, 0)
#define DPHY_ANA0_LPTX_SETC_MASK		GENMASK(6, 4)
#define DPHY_ANA0_PREEMPH_MASK			GENMASK(23, 8)

#define DPHY_ANA1_REG			0x50
#define DPHY_ANA1_SVTT_MASK			GENMASK(27, 24)
#define DPHY_ANA1_CSMPS_MASK			GENMASK(29, 28)
#define DPHY_ANA1_VTTMODE			BIT(31)

#define DPHY_ANA2_REG			0x54
#define DPHY_ANA2_ENIB				BIT(1)
#define DPHY_ANA2_ENCK_CPU			BIT(4)
#define DPHY_ANA2_ENP2S_CPU_MASK		GENMASK(27, 24)

#define DPHY_ANA3_REG			0x58
#define DPHY_ANA3_ENLDOR			BIT(18)
#define DPHY_ANA3_ENLDOD			BIT(24)
#define DPHY_ANA3_ENLDOC			BIT(25)
#define DPHY_ANA3_ENDIV				BIT(26)
#define DPHY_ANA3_ENVTTC			BIT(27)
#define DPHY_ANA3_ENVTTD_MASK			GENMASK(31, 28)

#define DPHY_ANA4_REG			0x5c
#define DPHY_ANA4_SOFT_RCAL_MASK		GENMASK(4, 0)
#define DPHY_ANA4_EN_SOFT_RCAL			BIT(5)
#define DPHY_ANA4_ON_RESCAL			BIT(6)
#define DPHY_ANA4_EN_RESCAL			BIT(7)
#define DPHY_ANA4_VLV_SET_MASK			GENMASK(10, 8)
#define DPHY_ANA4_VLPTX_SET_MASK		GENMASK(14, 12)
#define DPHY_ANA4_VTT_SET_MASK			GENMASK(18, 16)
#define DPHY_ANA4_VRES_SET_MASK			GENMASK(22, 20)
#define DPHY_ANA4_VREF_SOURCE			BIT(23)
#define DPHY_ANA4_IB_MASK			GENMASK(26, 24)
#define DPHY_ANA4_COMTEST_MASK			GENMASK(29, 28)
#define DPHY_ANA4_EN_COMTEST			BIT(30)
#define DPHY_ANA4_EN_MIPI			BIT(31)

#define DPHY_DBG0_REG			0xe0
#define DPHY_DBG0_LOCK				BIT(26)

/* DISPLL and combo PHY registers */
#define DPHY_PLL_REG0			0x104
#define DPHY_PLL_REG0_M1_MASK			GENMASK(3, 0)
#define DPHY_PLL_REG0_M0_MASK			GENMASK(5, 4)
#define DPHY_PLL_REG0_TDIV			BIT(6)
#define DPHY_PLL_REG0_NDET			BIT(7)
#define DPHY_PLL_REG0_N_MASK			GENMASK(15, 8)
#define DPHY_PLL_REG0_P_MASK			GENMASK(19, 16)
#define DPHY_PLL_REG0_PLL_EN			BIT(20)
#define DPHY_PLL_REG0_EN_LVS			BIT(21)
#define DPHY_PLL_REG0_LDO_EN			BIT(22)
#define DPHY_PLL_REG0_CP36_EN			BIT(23)
#define DPHY_PLL_REG0_M3_MASK			GENMASK(27, 24)
#define DPHY_PLL_REG0_M2_MASK			GENMASK(29, 28)
#define DPHY_PLL_REG0_REG_UPDATE		BIT(31)

#define DPHY_PLL_REG1			0x108
#define DPHY_PLL_REG1_VSETD_MASK		GENMASK(8, 6)
#define DPHY_PLL_REG1_VSETA_MASK		GENMASK(11, 9)
#define DPHY_PLL_REG1_LOCKDET_EN		BIT(12)
#define DPHY_PLL_REG1_PLL_CP_MASK		GENMASK(20, 16)
#define DPHY_PLL_REG1_LS_GATING			BIT(21)
#define DPHY_PLL_REG1_HS_GATING			BIT(22)

#define DPHY_PLL_REG2			0x10c
#define DPHY_PLL_REG2_FRAC_MASK			GENMASK(11, 0)
#define DPHY_PLL_REG2_SS_INT_MASK		GENMASK(19, 12)
#define DPHY_PLL_REG2_SS_FRAC_MASK		GENMASK(28, 20)
#define DPHY_PLL_REG2_SS_EN			BIT(29)
#define DPHY_PLL_REG2_FF_EN			BIT(30)
#define DPHY_PLL_REG2_SDM_EN			BIT(31)

#define COMBO_PHY_REG0			0x110
#define COMBO_PHY_REG0_EN_CP			BIT(0)
#define COMBO_PHY_REG0_EN_COMBOLDO		BIT(1)
#define COMBO_PHY_REG0_EN_LVDS			BIT(2)
#define COMBO_PHY_REG0_EN_MIPI			BIT(3)
#define COMBO_PHY_REG0_EN_TEST_0P8		BIT(4)
#define COMBO_PHY_REG0_EN_TEST_COMBOLDO		BIT(5)

#define COMBO_PHY_REG1			0x114
#define COMBO_PHY_REG1_VREF0P8_MASK		GENMASK(2, 0)
#define COMBO_PHY_REG1_VREF1P6_MASK		GENMASK(6, 4)

#define COMBO_PHY_REG2			0x118
#define COMBO_PHY_REG2_HS_STOP_DLY_MASK		GENMASK(7, 0)

#define DISPLL_VCO_MIN_HZ		1260000000ULL
#define DISPLL_VCO_MAX_HZ		2520000000ULL
#define DISPLL_N_MIN			53
#define DISPLL_N_MAX			105
#define DISPLL_M_EVEN_MAX		4
#define DISPLL_M_ODD_MAX		16
#define DISPLL_NUM_CLKS			4

#define DPHY_TX_TIME1_CK_PREP		7
#define DPHY_TX_TIME1_CK_ZERO		50
#define DPHY_TX_TIME1_CK_PRE		3
#define DPHY_TX_TIME1_CK_POST		10
#define DPHY_TX_TIME2_CK_TRAIL		30
#define DPHY_TX_TIME4_HSTX_ANA		3
#define COMBO_PHY_HS_STOP_DLY		20

#define LVDS_DPHY_ANA4_VAL		0x84000000
#define LVDS_DPHY_ANA3_VAL		0x01040000
#define LVDS_COMBO_PHY_REG1_VAL		0x43

struct sun8i_t153_combophy_band {
	unsigned long min_rate;
	unsigned long max_rate;
	u32 dphy_tx_time0;
	u32 dphy_ana0;
	u32 dphy_ana4;
	u32 combo_phy_reg0;
	u32 combo_phy_reg1;
};

struct sun8i_t153_combophy;

struct sun8i_t153_displl_clk {
	struct clk_hw hw;
	struct sun8i_t153_combophy *cphy;
	unsigned int id;
};

struct sun8i_t153_combophy {
	struct device *dev;
	struct regmap *regmap;
	struct clk *bus_clk;
	struct reset_control *rst;
	struct phy *phy;

	struct mutex lock; /* serializes PHY/DISPLL accesses and refcounts */
	unsigned int bus_refcount;
	unsigned int pll_refcount;

	enum phy_mode mode;
	bool powered_on;
	const struct sun8i_t153_combophy_band *band;

	/* Cached 1-based DISPLL dividers for safe recalc when PLL is off */
	u32 pll_n;
	u32 pll_p;
	u32 pll_m0;
	u32 pll_m1;
	u32 pll_m2;
	u32 pll_m3;

	struct sun8i_t153_displl_clk displl_clks[DISPLL_NUM_CLKS];
	struct clk_hw_onecell_data *hw_data;
};

static const struct sun8i_t153_combophy_band sun8i_t153_bands[] = {
	{
		.min_rate = 80000000UL,
		.max_rate = 499999999UL,
		.dphy_tx_time0 = 0x0506000e,
		.dphy_ana0 = 0x00000077,
		.dphy_ana4 = 0x84313400,
		.combo_phy_reg0 = COMBO_PHY_REG0_EN_CP |
				  COMBO_PHY_REG0_EN_COMBOLDO |
				  COMBO_PHY_REG0_EN_MIPI,
		.combo_phy_reg1 = 0x43,
	},
	{
		.min_rate = 500000000UL,
		.max_rate = 1000000000UL,
		.dphy_tx_time0 = 0x0a06000e,
		.dphy_ana0 = 0x00000077,
		.dphy_ana4 = 0x84313400,
		.combo_phy_reg0 = COMBO_PHY_REG0_EN_CP |
				  COMBO_PHY_REG0_EN_COMBOLDO |
				  COMBO_PHY_REG0_EN_MIPI,
		.combo_phy_reg1 = 0x43,
	},
};

static const struct regmap_config sun8i_t153_combophy_regmap_config = {
	.reg_bits = 32,
	.val_bits = 32,
	.reg_stride = 4,
	.max_register = COMBO_PHY_REG2,
};

static inline struct sun8i_t153_displl_clk *
hw_to_displl_clk(struct clk_hw *hw)
{
	return container_of(hw, struct sun8i_t153_displl_clk, hw);
}

static int sun8i_t153_combophy_bus_get(struct sun8i_t153_combophy *cphy)
{
	int ret;

	lockdep_assert_not_held(&cphy->lock);

	ret = reset_control_deassert(cphy->rst);
	if (ret)
		return ret;

	ret = clk_prepare_enable(cphy->bus_clk);
	if (ret) {
		reset_control_assert(cphy->rst);
		return ret;
	}

	mutex_lock(&cphy->lock);
	cphy->bus_refcount++;
	mutex_unlock(&cphy->lock);

	return 0;
}

static void sun8i_t153_combophy_bus_put(struct sun8i_t153_combophy *cphy)
{
	lockdep_assert_not_held(&cphy->lock);

	mutex_lock(&cphy->lock);
	cphy->bus_refcount--;
	mutex_unlock(&cphy->lock);

	clk_disable_unprepare(cphy->bus_clk);
	reset_control_assert(cphy->rst);
}

static bool sun8i_t153_displl_locked(unsigned int val, unsigned int *count)
{
	if (val & DPHY_DBG0_LOCK)
		return ++(*count) >= 3;

	*count = 0;
	return false;
}

static int sun8i_t153_displl_wait_lock(struct sun8i_t153_combophy *cphy)
{
	unsigned int val, count = 0;
	int ret;

	ret = regmap_read_poll_timeout(cphy->regmap, DPHY_DBG0_REG, val,
				       sun8i_t153_displl_locked(val, &count),
				       5, 10000);
	if (ret)
		return ret;

	usleep_range(20, 40);
	return 0;
}

/*
 * Find 1-based divider pair (div_a in 1..4, div_b in 1..16) and multiplier
 * n in 53..105 giving a VCO in [1.26, 2.52] GHz with the output frequency
 * closest to @target_rate.
 */
static unsigned long sun8i_t153_displl_calc_vco(unsigned long target_rate,
						unsigned long prate,
						unsigned long *best_vco,
						u32 *out_n,
						u32 *out_a,
						u32 *out_b)
{
	unsigned long best_rate = 0;
	unsigned long best_diff = ULONG_MAX;
	u32 best_n = DISPLL_N_MIN;
	u32 best_a = 1, best_b = 1;
	u32 a, b;

	if (!target_rate || !prate) {
		if (best_vco)
			*best_vco = 0;
		return 0;
	}

	for (a = 1; a <= DISPLL_M_EVEN_MAX; a++) {
		for (b = 1; b <= DISPLL_M_ODD_MAX; b++) {
			u32 div = a * b;
			u64 vco_target = (u64)target_rate * div;
			u64 vco;
			unsigned long out_rate, diff;
			u32 n;

			n = clamp_t(u64, DIV_ROUND_CLOSEST_ULL(vco_target, prate),
				    DISPLL_N_MIN, DISPLL_N_MAX);
			vco = (u64)prate * n;
			if (vco < DISPLL_VCO_MIN_HZ || vco > DISPLL_VCO_MAX_HZ)
				continue;

			out_rate = div_u64(vco, div);
			diff = abs_diff(out_rate, target_rate);
			if (diff < best_diff ||
			    (diff == best_diff && div < best_a * best_b)) {
				best_diff = diff;
				best_rate = out_rate;
				best_n = n;
				best_a = a;
				best_b = b;
				if (diff == 0)
					break;
			}
		}
		if (best_diff == 0)
			break;
	}

	if (best_vco)
		*best_vco = prate * best_n;
	if (out_n)
		*out_n = best_n;
	if (out_a)
		*out_a = best_a;
	if (out_b)
		*out_b = best_b;

	return best_rate;
}

/*
 * Factor a target post-divider for a fixed VCO rate into 1-based
 * (div_a in 1..4, div_b in 1..16).
 */
static unsigned long sun8i_t153_displl_calc_div(unsigned long target_rate,
						unsigned long vco,
						u32 *out_a, u32 *out_b)
{
	unsigned long best_rate = 0;
	unsigned long best_diff = ULONG_MAX;
	u32 best_a = 1, best_b = 1;
	u32 a, b;

	if (!target_rate || !vco)
		return 0;

	for (a = 1; a <= DISPLL_M_EVEN_MAX; a++) {
		for (b = 1; b <= DISPLL_M_ODD_MAX; b++) {
			u32 div = a * b;
			unsigned long out_rate = DIV_ROUND_CLOSEST(vco, div);
			unsigned long diff = abs_diff(out_rate, target_rate);

			if (diff < best_diff ||
			    (diff == best_diff && a < best_a)) {
				best_diff = diff;
				best_rate = out_rate;
				best_a = a;
				best_b = b;
				if (diff == 0)
					break;
			}
		}
		if (best_diff == 0)
			break;
	}

	if (out_a)
		*out_a = best_a;
	if (out_b)
		*out_b = best_b;

	return best_rate;
}

static void sun8i_t153_displl_sync_cache(struct sun8i_t153_combophy *cphy)
{
	unsigned int val;

	lockdep_assert_held(&cphy->lock);

	if (!cphy->pll_refcount)
		return;

	regmap_read(cphy->regmap, DPHY_PLL_REG0, &val);
	cphy->pll_n = FIELD_GET(DPHY_PLL_REG0_N_MASK, val);
	cphy->pll_p = FIELD_GET(DPHY_PLL_REG0_P_MASK, val) + 1;
	cphy->pll_m0 = FIELD_GET(DPHY_PLL_REG0_M0_MASK, val) + 1;
	cphy->pll_m1 = FIELD_GET(DPHY_PLL_REG0_M1_MASK, val) + 1;
	cphy->pll_m2 = FIELD_GET(DPHY_PLL_REG0_M2_MASK, val) + 1;
	cphy->pll_m3 = FIELD_GET(DPHY_PLL_REG0_M3_MASK, val) + 1;
}

static int sun8i_t153_displl_prepare(struct clk_hw *hw)
{
	struct sun8i_t153_displl_clk *dclk = hw_to_displl_clk(hw);
	struct sun8i_t153_combophy *cphy = dclk->cphy;
	int ret;

	ret = sun8i_t153_combophy_bus_get(cphy);
	if (ret)
		return ret;

	mutex_lock(&cphy->lock);

	if (cphy->pll_refcount > 0) {
		cphy->pll_refcount++;
		mutex_unlock(&cphy->lock);
		return 0;
	}

	regmap_write(cphy->regmap, DPHY_PLL_REG2, 0);
	regmap_update_bits(cphy->regmap, DPHY_PLL_REG0,
			   DPHY_PLL_REG0_M1_MASK | DPHY_PLL_REG0_M0_MASK |
			   DPHY_PLL_REG0_N_MASK | DPHY_PLL_REG0_P_MASK |
			   DPHY_PLL_REG0_M3_MASK | DPHY_PLL_REG0_M2_MASK |
			   DPHY_PLL_REG0_LDO_EN | DPHY_PLL_REG0_PLL_EN |
			   DPHY_PLL_REG0_EN_LVS | DPHY_PLL_REG0_REG_UPDATE,
			   FIELD_PREP(DPHY_PLL_REG0_M1_MASK, cphy->pll_m1 - 1) |
			   FIELD_PREP(DPHY_PLL_REG0_M0_MASK, cphy->pll_m0 - 1) |
			   FIELD_PREP(DPHY_PLL_REG0_N_MASK, cphy->pll_n) |
			   FIELD_PREP(DPHY_PLL_REG0_P_MASK, cphy->pll_p - 1) |
			   FIELD_PREP(DPHY_PLL_REG0_M3_MASK, cphy->pll_m3 - 1) |
			   FIELD_PREP(DPHY_PLL_REG0_M2_MASK, cphy->pll_m2 - 1) |
			   DPHY_PLL_REG0_LDO_EN | DPHY_PLL_REG0_PLL_EN |
			   DPHY_PLL_REG0_EN_LVS | DPHY_PLL_REG0_REG_UPDATE);
	regmap_update_bits(cphy->regmap, DPHY_PLL_REG1,
			   DPHY_PLL_REG1_HS_GATING | DPHY_PLL_REG1_LS_GATING |
			   DPHY_PLL_REG1_LOCKDET_EN,
			   DPHY_PLL_REG1_HS_GATING | DPHY_PLL_REG1_LS_GATING |
			   DPHY_PLL_REG1_LOCKDET_EN);

	ret = sun8i_t153_displl_wait_lock(cphy);
	if (ret) {
		dev_err(cphy->dev, "DISPLL failed to lock\n");
		regmap_update_bits(cphy->regmap, DPHY_PLL_REG1,
				   DPHY_PLL_REG1_HS_GATING |
				   DPHY_PLL_REG1_LS_GATING |
				   DPHY_PLL_REG1_LOCKDET_EN, 0);
		regmap_update_bits(cphy->regmap, DPHY_PLL_REG0,
				   DPHY_PLL_REG0_LDO_EN |
				   DPHY_PLL_REG0_PLL_EN |
				   DPHY_PLL_REG0_EN_LVS |
				   DPHY_PLL_REG0_REG_UPDATE, 0);
		mutex_unlock(&cphy->lock);
		sun8i_t153_combophy_bus_put(cphy);
		return ret;
	}

	cphy->pll_refcount = 1;
	mutex_unlock(&cphy->lock);
	return 0;
}

static void sun8i_t153_displl_unprepare(struct clk_hw *hw)
{
	struct sun8i_t153_displl_clk *dclk = hw_to_displl_clk(hw);
	struct sun8i_t153_combophy *cphy = dclk->cphy;

	mutex_lock(&cphy->lock);

	if (--cphy->pll_refcount == 0) {
		regmap_update_bits(cphy->regmap, DPHY_PLL_REG1,
				   DPHY_PLL_REG1_HS_GATING |
				   DPHY_PLL_REG1_LS_GATING |
				   DPHY_PLL_REG1_LOCKDET_EN, 0);
		regmap_update_bits(cphy->regmap, DPHY_PLL_REG0,
				   DPHY_PLL_REG0_LDO_EN |
				   DPHY_PLL_REG0_PLL_EN |
				   DPHY_PLL_REG0_EN_LVS |
				   DPHY_PLL_REG0_REG_UPDATE, 0);
		usleep_range(20, 40);
	}

	mutex_unlock(&cphy->lock);
	sun8i_t153_combophy_bus_put(cphy);
}

static int sun8i_t153_displl_is_prepared(struct clk_hw *hw)
{
	struct sun8i_t153_displl_clk *dclk = hw_to_displl_clk(hw);
	struct sun8i_t153_combophy *cphy = dclk->cphy;
	int prepared;

	mutex_lock(&cphy->lock);
	prepared = cphy->pll_refcount > 0;
	mutex_unlock(&cphy->lock);

	return prepared;
}

static unsigned long sun8i_t153_displl_recalc_rate(struct clk_hw *hw,
						   unsigned long parent_rate)
{
	struct sun8i_t153_displl_clk *dclk = hw_to_displl_clk(hw);
	struct sun8i_t153_combophy *cphy = dclk->cphy;
	u32 n, p;

	mutex_lock(&cphy->lock);
	sun8i_t153_displl_sync_cache(cphy);
	n = cphy->pll_n;
	p = cphy->pll_p;
	mutex_unlock(&cphy->lock);

	if (!p)
		return 0;

	return parent_rate * n / p;
}

static int sun8i_t153_displl_determine_rate(struct clk_hw *hw,
					    struct clk_rate_request *req)
{
	unsigned long prate = req->best_parent_rate;
	u32 n;

	if (!prate)
		return -EINVAL;

	n = clamp_t(u64, DIV_ROUND_CLOSEST_ULL(req->rate, prate),
		    DISPLL_N_MIN, DISPLL_N_MAX);
	req->rate = prate * n;

	return 0;
}

static int sun8i_t153_displl_set_rate(struct clk_hw *hw, unsigned long rate,
				      unsigned long parent_rate)
{
	struct sun8i_t153_displl_clk *dclk = hw_to_displl_clk(hw);
	struct sun8i_t153_combophy *cphy = dclk->cphy;
	u32 n;
	int ret;

	if (!parent_rate)
		return -EINVAL;

	n = clamp_t(u64, DIV_ROUND_CLOSEST_ULL(rate, parent_rate),
		    DISPLL_N_MIN, DISPLL_N_MAX);

	ret = sun8i_t153_combophy_bus_get(cphy);
	if (ret)
		return ret;

	mutex_lock(&cphy->lock);

	regmap_write(cphy->regmap, DPHY_PLL_REG2, 0);
	regmap_update_bits(cphy->regmap, DPHY_PLL_REG0,
			   DPHY_PLL_REG0_N_MASK | DPHY_PLL_REG0_P_MASK,
			   FIELD_PREP(DPHY_PLL_REG0_N_MASK, n) |
			   FIELD_PREP(DPHY_PLL_REG0_P_MASK, 0));
	usleep_range(20, 40);
	regmap_update_bits(cphy->regmap, DPHY_PLL_REG0,
			   DPHY_PLL_REG0_REG_UPDATE,
			   DPHY_PLL_REG0_REG_UPDATE);

	cphy->pll_n = n;
	cphy->pll_p = 1;

	if (cphy->pll_refcount > 0) {
		ret = sun8i_t153_displl_wait_lock(cphy);
		if (ret)
			dev_err(cphy->dev, "DISPLL failed to relock\n");
	}

	mutex_unlock(&cphy->lock);
	sun8i_t153_combophy_bus_put(cphy);

	return ret;
}

static unsigned long
sun8i_t153_displl_div_recalc_rate(struct clk_hw *hw, unsigned long parent_rate)
{
	struct sun8i_t153_displl_clk *dclk = hw_to_displl_clk(hw);
	struct sun8i_t153_combophy *cphy = dclk->cphy;
	u32 div_a, div_b;

	mutex_lock(&cphy->lock);
	sun8i_t153_displl_sync_cache(cphy);
	if (dclk->id == SUN8I_T153_DISPLL_DSI_HS) {
		div_a = cphy->pll_m0;
		div_b = cphy->pll_m1;
	} else {
		div_a = cphy->pll_m2;
		div_b = cphy->pll_m3;
	}
	mutex_unlock(&cphy->lock);

	if (!div_a || !div_b)
		return 0;

	return parent_rate / (div_a * div_b);
}

static int sun8i_t153_displl_hs_determine_rate(struct clk_hw *hw,
					       struct clk_rate_request *req)
{
	unsigned long prate;
	unsigned long vco = 0;

	if (!req->best_parent_hw)
		return -EINVAL;

	prate = clk_hw_get_rate(clk_hw_get_parent(req->best_parent_hw));
	req->rate = sun8i_t153_displl_calc_vco(req->rate, prate, &vco,
					       NULL, NULL, NULL);
	if (!req->rate)
		return -EINVAL;

	req->best_parent_rate = vco;
	return 0;
}

static int sun8i_t153_displl_ls_determine_rate(struct clk_hw *hw,
					       struct clk_rate_request *req)
{
	unsigned long rate;

	rate = sun8i_t153_displl_calc_div(req->rate, req->best_parent_rate,
					  NULL, NULL);
	if (!rate)
		return -EINVAL;

	req->rate = rate;
	return 0;
}

static int sun8i_t153_displl_div_set_rate(struct clk_hw *hw, unsigned long rate,
					  unsigned long parent_rate)
{
	struct sun8i_t153_displl_clk *dclk = hw_to_displl_clk(hw);
	struct sun8i_t153_combophy *cphy = dclk->cphy;
	u32 div_a, div_b;
	int ret;

	if (!sun8i_t153_displl_calc_div(rate, parent_rate, &div_a, &div_b))
		return -EINVAL;

	ret = sun8i_t153_combophy_bus_get(cphy);
	if (ret)
		return ret;

	mutex_lock(&cphy->lock);

	/* Logical dividers are 1-based; subtract 1 once when packing register. */
	if (dclk->id == SUN8I_T153_DISPLL_DSI_HS) {
		regmap_update_bits(cphy->regmap, DPHY_PLL_REG0,
				   DPHY_PLL_REG0_M0_MASK |
				   DPHY_PLL_REG0_M1_MASK |
				   DPHY_PLL_REG0_REG_UPDATE,
				   FIELD_PREP(DPHY_PLL_REG0_M0_MASK, div_a - 1) |
				   FIELD_PREP(DPHY_PLL_REG0_M1_MASK, div_b - 1) |
				   DPHY_PLL_REG0_REG_UPDATE);
		cphy->pll_m0 = div_a;
		cphy->pll_m1 = div_b;
	} else {
		regmap_update_bits(cphy->regmap, DPHY_PLL_REG0,
				   DPHY_PLL_REG0_M2_MASK |
				   DPHY_PLL_REG0_M3_MASK |
				   DPHY_PLL_REG0_REG_UPDATE,
				   FIELD_PREP(DPHY_PLL_REG0_M2_MASK, div_a - 1) |
				   FIELD_PREP(DPHY_PLL_REG0_M3_MASK, div_b - 1) |
				   DPHY_PLL_REG0_REG_UPDATE);
		cphy->pll_m2 = div_a;
		cphy->pll_m3 = div_b;
	}

	mutex_unlock(&cphy->lock);
	sun8i_t153_combophy_bus_put(cphy);

	return 0;
}

static const struct clk_ops sun8i_t153_displl_ops = {
	.prepare = sun8i_t153_displl_prepare,
	.unprepare = sun8i_t153_displl_unprepare,
	.is_prepared = sun8i_t153_displl_is_prepared,
	.recalc_rate = sun8i_t153_displl_recalc_rate,
	.determine_rate = sun8i_t153_displl_determine_rate,
	.set_rate = sun8i_t153_displl_set_rate,
};

static const struct clk_ops sun8i_t153_displl_hs_ops = {
	.recalc_rate = sun8i_t153_displl_div_recalc_rate,
	.determine_rate = sun8i_t153_displl_hs_determine_rate,
	.set_rate = sun8i_t153_displl_div_set_rate,
};

static const struct clk_ops sun8i_t153_displl_ls_ops = {
	.recalc_rate = sun8i_t153_displl_div_recalc_rate,
	.determine_rate = sun8i_t153_displl_ls_determine_rate,
	.set_rate = sun8i_t153_displl_div_set_rate,
};

static int sun8i_t153_displl_register(struct sun8i_t153_combophy *cphy)
{
	struct device *dev = cphy->dev;
	struct clk_hw_onecell_data *hw_data;
	struct clk_hw *pll_hw;
	const struct clk_parent_data hosc_parent[] = {
		{ .fw_name = "hosc" },
	};
	const struct clk_hw *pll_parents[1];
	struct {
		unsigned int id;
		const char *name;
		const struct clk_ops *ops;
		unsigned long flags;
	} clk_descs[DISPLL_NUM_CLKS] = {
		{
			.id = SUN8I_T153_DISPLL,
			.name = "displl",
			.ops = &sun8i_t153_displl_ops,
			.flags = CLK_SET_RATE_UNGATE,
		},
		{
			.id = SUN8I_T153_DISPLL_DSI_LS,
			.name = "displl-dsi-ls",
			.ops = &sun8i_t153_displl_ls_ops,
			.flags = CLK_SET_RATE_NO_REPARENT,
		},
		{
			.id = SUN8I_T153_DISPLL_DSI_HS,
			.name = "displl-dsi-hs",
			.ops = &sun8i_t153_displl_hs_ops,
			.flags = CLK_SET_RATE_NO_REPARENT | CLK_SET_RATE_PARENT,
		},
		{
			.id = SUN8I_T153_DISPLL_LVDS_RGB,
			.name = "displl-lvds-rgb",
			.ops = &sun8i_t153_displl_hs_ops,
			.flags = CLK_SET_RATE_NO_REPARENT | CLK_SET_RATE_PARENT,
		},
	};
	int i, ret;

	/* Initialize cached 1-based dividers to valid in-range defaults. */
	cphy->pll_n = DISPLL_N_MIN;
	cphy->pll_p = 1;
	cphy->pll_m0 = 1;
	cphy->pll_m1 = 4;
	cphy->pll_m2 = 1;
	cphy->pll_m3 = 1;

	hw_data = devm_kzalloc(dev, struct_size(hw_data, hws, DISPLL_NUM_CLKS),
			       GFP_KERNEL);
	if (!hw_data)
		return -ENOMEM;

	hw_data->num = DISPLL_NUM_CLKS;
	pll_hw = &cphy->displl_clks[SUN8I_T153_DISPLL].hw;
	pll_parents[0] = pll_hw;

	for (i = 0; i < DISPLL_NUM_CLKS; i++) {
		struct sun8i_t153_displl_clk *dclk = &cphy->displl_clks[i];
		struct clk_init_data init = {
			.name = clk_descs[i].name,
			.ops = clk_descs[i].ops,
			.flags = clk_descs[i].flags,
			.num_parents = 1,
		};

		if (i == SUN8I_T153_DISPLL)
			init.parent_data = hosc_parent;
		else
			init.parent_hws = pll_parents;

		dclk->cphy = cphy;
		dclk->id = clk_descs[i].id;
		dclk->hw.init = &init;

		ret = devm_clk_hw_register(dev, &dclk->hw);
		if (ret) {
			dev_err(dev, "failed to register %s clock: %d\n",
				clk_descs[i].name, ret);
			return ret;
		}

		hw_data->hws[clk_descs[i].id] = &dclk->hw;
	}

	cphy->hw_data = hw_data;
	return devm_of_clk_add_hw_provider(dev, of_clk_hw_onecell_get, hw_data);
}

static const struct sun8i_t153_combophy_band *
sun8i_t153_combophy_select_band(unsigned long hs_clk_rate)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(sun8i_t153_bands); i++) {
		if (hs_clk_rate >= sun8i_t153_bands[i].min_rate &&
		    hs_clk_rate <= sun8i_t153_bands[i].max_rate)
			return &sun8i_t153_bands[i];
	}

	return NULL;
}

static int sun8i_t153_combophy_init(struct phy *phy)
{
	struct sun8i_t153_combophy *cphy = phy_get_drvdata(phy);

	return sun8i_t153_combophy_bus_get(cphy);
}

static int sun8i_t153_combophy_exit(struct phy *phy)
{
	struct sun8i_t153_combophy *cphy = phy_get_drvdata(phy);

	sun8i_t153_combophy_bus_put(cphy);
	return 0;
}

static int sun8i_t153_combophy_set_mode(struct phy *phy, enum phy_mode mode,
					int submode)
{
	struct sun8i_t153_combophy *cphy = phy_get_drvdata(phy);

	if (mode != PHY_MODE_MIPI_DPHY && mode != PHY_MODE_LVDS)
		return -EINVAL;

	mutex_lock(&cphy->lock);
	if (cphy->powered_on && mode != cphy->mode) {
		mutex_unlock(&cphy->lock);
		return -EBUSY;
	}
	cphy->mode = mode;
	mutex_unlock(&cphy->lock);

	return 0;
}

static int sun8i_t153_combophy_configure(struct phy *phy,
					 union phy_configure_opts *opts)
{
	struct sun8i_t153_combophy *cphy = phy_get_drvdata(phy);
	struct phy_configure_opts_mipi_dphy *cfg = &opts->mipi_dphy;
	const struct sun8i_t153_combophy_band *band;
	unsigned int lane_mask;
	int ret;

	mutex_lock(&cphy->lock);

	if (cphy->mode != PHY_MODE_MIPI_DPHY) {
		mutex_unlock(&cphy->lock);
		return -EINVAL;
	}

	if (!cphy->bus_refcount) {
		mutex_unlock(&cphy->lock);
		return -EIO;
	}

	if (!cfg->lanes || cfg->lanes > 4 || !cfg->hs_clk_rate) {
		mutex_unlock(&cphy->lock);
		return -EINVAL;
	}

	ret = phy_mipi_dphy_config_validate(cfg);
	if (ret) {
		mutex_unlock(&cphy->lock);
		return ret;
	}

	band = sun8i_t153_combophy_select_band(cfg->hs_clk_rate);
	if (!band) {
		dev_warn(cphy->dev,
			 "hs_clk_rate %lu Hz outside band table, using default\n",
			 cfg->hs_clk_rate);
		band = &sun8i_t153_bands[0];
	}

	cphy->band = band;
	lane_mask = GENMASK(cfg->lanes - 1, 0);

	regmap_write(cphy->regmap, DPHY_GCTL_REG, 0);
	regmap_update_bits(cphy->regmap, DPHY_TX_CTL_REG,
			   DPHY_TX_CTL_HSTX_CLK_CONT,
			   DPHY_TX_CTL_HSTX_CLK_CONT);

	regmap_write(cphy->regmap, DPHY_TX_TIME1_REG,
		     FIELD_PREP(DPHY_TX_TIME1_CK_PREP_MASK,
				DPHY_TX_TIME1_CK_PREP) |
		     FIELD_PREP(DPHY_TX_TIME1_CK_ZERO_MASK,
				DPHY_TX_TIME1_CK_ZERO) |
		     FIELD_PREP(DPHY_TX_TIME1_CK_PRE_MASK,
				DPHY_TX_TIME1_CK_PRE) |
		     FIELD_PREP(DPHY_TX_TIME1_CK_POST_MASK,
				DPHY_TX_TIME1_CK_POST));
	regmap_write(cphy->regmap, DPHY_TX_TIME2_REG,
		     FIELD_PREP(DPHY_TX_TIME2_CK_TRAIL_MASK,
				DPHY_TX_TIME2_CK_TRAIL));
	regmap_write(cphy->regmap, DPHY_TX_TIME3_REG, 0);
	regmap_write(cphy->regmap, DPHY_TX_TIME4_REG,
		     FIELD_PREP(DPHY_TX_TIME4_HSTX_ANA0_MASK,
				DPHY_TX_TIME4_HSTX_ANA) |
		     FIELD_PREP(DPHY_TX_TIME4_HSTX_ANA1_MASK,
				DPHY_TX_TIME4_HSTX_ANA));

	regmap_update_bits(cphy->regmap, DPHY_ANA3_REG,
			   DPHY_ANA3_ENVTTD_MASK,
			   FIELD_PREP(DPHY_ANA3_ENVTTD_MASK, lane_mask));
	regmap_update_bits(cphy->regmap, DPHY_ANA2_REG,
			   DPHY_ANA2_ENP2S_CPU_MASK,
			   FIELD_PREP(DPHY_ANA2_ENP2S_CPU_MASK, lane_mask));
	regmap_update_bits(cphy->regmap, DPHY_GCTL_REG,
			   DPHY_GCTL_LANE_NUM_MASK,
			   FIELD_PREP(DPHY_GCTL_LANE_NUM_MASK, cfg->lanes - 1));

	mutex_unlock(&cphy->lock);
	return 0;
}

static void sun8i_t153_combophy_dphy_power_on(struct sun8i_t153_combophy *cphy)
{
	const struct sun8i_t153_combophy_band *band = cphy->band;

	if (!band)
		band = &sun8i_t153_bands[0];

	regmap_update_bits(cphy->regmap, DPHY_TX_TIME0_REG,
			   DPHY_TX_TIME0_CFG_MASK, band->dphy_tx_time0);
	regmap_write(cphy->regmap, DPHY_ANA4_REG,
		     band->dphy_ana4 & ~DPHY_ANA4_EN_MIPI);

	regmap_set_bits(cphy->regmap, DPHY_ANA2_REG,
			DPHY_ANA2_ENCK_CPU | DPHY_ANA2_ENIB);
	regmap_set_bits(cphy->regmap, DPHY_ANA3_REG,
			DPHY_ANA3_ENLDOR | DPHY_ANA3_ENLDOC | DPHY_ANA3_ENLDOD);

	regmap_update_bits(cphy->regmap, DPHY_ANA0_REG,
			   DPHY_ANA0_LPTX_SETR_MASK |
			   DPHY_ANA0_LPTX_SETC_MASK |
			   DPHY_ANA0_PREEMPH_MASK,
			   band->dphy_ana0);

	regmap_write(cphy->regmap, COMBO_PHY_REG0, band->combo_phy_reg0);
	regmap_write(cphy->regmap, COMBO_PHY_REG1, band->combo_phy_reg1);
	regmap_set_bits(cphy->regmap, DPHY_ANA4_REG,
			band->dphy_ana4 & DPHY_ANA4_EN_MIPI);
	regmap_update_bits(cphy->regmap, COMBO_PHY_REG2,
			   COMBO_PHY_REG2_HS_STOP_DLY_MASK,
			   FIELD_PREP(COMBO_PHY_REG2_HS_STOP_DLY_MASK,
				      COMBO_PHY_HS_STOP_DLY));
	udelay(1);

	regmap_set_bits(cphy->regmap, DPHY_ANA3_REG,
			DPHY_ANA3_ENVTTC | DPHY_ANA3_ENDIV);
	regmap_set_bits(cphy->regmap, DPHY_ANA2_REG, DPHY_ANA2_ENCK_CPU);
	regmap_set_bits(cphy->regmap, DPHY_ANA1_REG, DPHY_ANA1_VTTMODE);
	regmap_set_bits(cphy->regmap, DPHY_GCTL_REG, DPHY_GCTL_MODULE_EN);
}

static void sun8i_t153_combophy_dphy_power_off(struct sun8i_t153_combophy *cphy)
{
	regmap_clear_bits(cphy->regmap, DPHY_GCTL_REG, DPHY_GCTL_MODULE_EN);
	regmap_clear_bits(cphy->regmap, DPHY_TX_TIME0_REG,
			  DPHY_TX_TIME0_CFG_MASK);
	udelay(1);

	regmap_clear_bits(cphy->regmap, DPHY_ANA2_REG,
			  DPHY_ANA2_ENP2S_CPU_MASK);
	regmap_clear_bits(cphy->regmap, DPHY_ANA1_REG, DPHY_ANA1_VTTMODE);
	udelay(1);

	regmap_clear_bits(cphy->regmap, DPHY_ANA2_REG, DPHY_ANA2_ENCK_CPU);
	udelay(1);

	regmap_clear_bits(cphy->regmap, DPHY_ANA3_REG, DPHY_ANA3_ENDIV);
	udelay(1);

	regmap_clear_bits(cphy->regmap, DPHY_ANA3_REG,
			  DPHY_ANA3_ENVTTD_MASK | DPHY_ANA3_ENVTTC);
	udelay(1);

	regmap_clear_bits(cphy->regmap, DPHY_ANA3_REG,
			  DPHY_ANA3_ENLDOD | DPHY_ANA3_ENLDOC |
			  DPHY_ANA3_ENLDOR);
	udelay(5);

	regmap_clear_bits(cphy->regmap, DPHY_ANA2_REG, DPHY_ANA2_ENIB);
	regmap_write(cphy->regmap, DPHY_ANA4_REG, 0);
	regmap_clear_bits(cphy->regmap, DPHY_ANA1_REG,
			  DPHY_ANA1_SVTT_MASK | DPHY_ANA1_CSMPS_MASK |
			  DPHY_ANA1_VTTMODE);
	regmap_clear_bits(cphy->regmap, DPHY_ANA0_REG,
			  DPHY_ANA0_LPTX_SETR_MASK | DPHY_ANA0_LPTX_SETC_MASK);
	regmap_write(cphy->regmap, COMBO_PHY_REG0, 0);
	regmap_write(cphy->regmap, COMBO_PHY_REG1, 0);
}

static void sun8i_t153_combophy_lvds_power_on(struct sun8i_t153_combophy *cphy)
{
	regmap_write(cphy->regmap, COMBO_PHY_REG1, LVDS_COMBO_PHY_REG1_VAL);
	regmap_write(cphy->regmap, COMBO_PHY_REG0, COMBO_PHY_REG0_EN_CP);
	udelay(5);
	regmap_write(cphy->regmap, COMBO_PHY_REG0,
		     COMBO_PHY_REG0_EN_CP | COMBO_PHY_REG0_EN_LVDS);
	udelay(5);
	regmap_write(cphy->regmap, COMBO_PHY_REG0,
		     COMBO_PHY_REG0_EN_CP | COMBO_PHY_REG0_EN_COMBOLDO |
		     COMBO_PHY_REG0_EN_LVDS);

	regmap_write(cphy->regmap, DPHY_ANA4_REG, LVDS_DPHY_ANA4_VAL);
	regmap_write(cphy->regmap, DPHY_ANA3_REG, LVDS_DPHY_ANA3_VAL);
	regmap_clear_bits(cphy->regmap, DPHY_ANA2_REG, DPHY_ANA2_ENIB);
	regmap_write(cphy->regmap, DPHY_ANA1_REG, 0);
}

static void sun8i_t153_combophy_lvds_power_off(struct sun8i_t153_combophy *cphy)
{
	regmap_write(cphy->regmap, COMBO_PHY_REG1, 0);
	regmap_write(cphy->regmap, COMBO_PHY_REG0, 0);
	regmap_write(cphy->regmap, DPHY_ANA4_REG, 0);
	regmap_write(cphy->regmap, DPHY_ANA3_REG, 0);
	regmap_write(cphy->regmap, DPHY_ANA1_REG, 0);
}

static int sun8i_t153_combophy_power_on(struct phy *phy)
{
	struct sun8i_t153_combophy *cphy = phy_get_drvdata(phy);
	int ret = 0;

	mutex_lock(&cphy->lock);

	if (!cphy->bus_refcount) {
		mutex_unlock(&cphy->lock);
		return -EIO;
	}

	switch (cphy->mode) {
	case PHY_MODE_MIPI_DPHY:
		sun8i_t153_combophy_dphy_power_on(cphy);
		break;
	case PHY_MODE_LVDS:
		sun8i_t153_combophy_lvds_power_on(cphy);
		break;
	default:
		ret = -EINVAL;
		break;
	}

	if (!ret)
		cphy->powered_on = true;

	mutex_unlock(&cphy->lock);
	return ret;
}

static int sun8i_t153_combophy_power_off(struct phy *phy)
{
	struct sun8i_t153_combophy *cphy = phy_get_drvdata(phy);

	mutex_lock(&cphy->lock);

	if (!cphy->bus_refcount) {
		cphy->powered_on = false;
		mutex_unlock(&cphy->lock);
		return 0;
	}

	switch (cphy->mode) {
	case PHY_MODE_MIPI_DPHY:
		sun8i_t153_combophy_dphy_power_off(cphy);
		break;
	case PHY_MODE_LVDS:
		sun8i_t153_combophy_lvds_power_off(cphy);
		break;
	default:
		break;
	}

	cphy->powered_on = false;
	mutex_unlock(&cphy->lock);
	return 0;
}

static const struct phy_ops sun8i_t153_combophy_ops = {
	.init = sun8i_t153_combophy_init,
	.exit = sun8i_t153_combophy_exit,
	.set_mode = sun8i_t153_combophy_set_mode,
	.configure = sun8i_t153_combophy_configure,
	.power_on = sun8i_t153_combophy_power_on,
	.power_off = sun8i_t153_combophy_power_off,
	.owner = THIS_MODULE,
};

static int sun8i_t153_combophy_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct sun8i_t153_combophy *cphy;
	struct phy_provider *phy_provider;
	void __iomem *base;
	struct clk *hosc_clk;
	int ret;

	cphy = devm_kzalloc(dev, sizeof(*cphy), GFP_KERNEL);
	if (!cphy)
		return -ENOMEM;

	cphy->dev = dev;
	cphy->mode = PHY_MODE_INVALID;
	cphy->band = &sun8i_t153_bands[0];

	ret = devm_mutex_init(dev, &cphy->lock);
	if (ret)
		return ret;

	base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(base))
		return PTR_ERR(base);

	cphy->regmap = devm_regmap_init_mmio(dev, base,
					     &sun8i_t153_combophy_regmap_config);
	if (IS_ERR(cphy->regmap))
		return dev_err_probe(dev, PTR_ERR(cphy->regmap),
				     "failed to create regmap\n");

	cphy->bus_clk = devm_clk_get(dev, "bus");
	if (IS_ERR(cphy->bus_clk))
		return dev_err_probe(dev, PTR_ERR(cphy->bus_clk),
				     "failed to get bus clock\n");

	hosc_clk = devm_clk_get(dev, "hosc");
	if (IS_ERR(hosc_clk))
		return dev_err_probe(dev, PTR_ERR(hosc_clk),
				     "failed to get hosc clock\n");

	cphy->rst = devm_reset_control_get_shared(dev, NULL);
	if (IS_ERR(cphy->rst))
		return dev_err_probe(dev, PTR_ERR(cphy->rst),
				     "failed to get shared reset\n");

	ret = sun8i_t153_displl_register(cphy);
	if (ret)
		return ret;

	cphy->phy = devm_phy_create(dev, NULL, &sun8i_t153_combophy_ops);
	if (IS_ERR(cphy->phy))
		return dev_err_probe(dev, PTR_ERR(cphy->phy),
				     "failed to create PHY\n");

	phy_set_drvdata(cphy->phy, cphy);
	platform_set_drvdata(pdev, cphy);

	phy_provider = devm_of_phy_provider_register(dev, of_phy_simple_xlate);
	if (IS_ERR(phy_provider))
		return PTR_ERR(phy_provider);

	return 0;
}

static const struct of_device_id sun8i_t153_combophy_of_match[] = {
	{ .compatible = "allwinner,sun8i-t153-dsi-combophy" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, sun8i_t153_combophy_of_match);

static struct platform_driver sun8i_t153_combophy_driver = {
	.probe = sun8i_t153_combophy_probe,
	.driver = {
		.name = "sun8i-t153-dsi-combophy",
		.of_match_table = sun8i_t153_combophy_of_match,
	},
};
module_platform_driver(sun8i_t153_combophy_driver);

MODULE_AUTHOR("Allwinner Technology Co., Ltd.");
MODULE_DESCRIPTION("Allwinner T153 MIPI DSI / LVDS Combo PHY and DISPLL driver");
MODULE_LICENSE("GPL");
