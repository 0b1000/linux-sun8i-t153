/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Allwinner T153 (sun8i-t153) G2D200 V4L2 mem2mem driver
 */

#ifndef _SUN8I_G2D_H_
#define _SUN8I_G2D_H_

#include <linux/bits.h>
#include <linux/build_bug.h>
#include <linux/spinlock.h>
#include <linux/types.h>
#include <linux/workqueue.h>

#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-mem2mem.h>
#include <media/videobuf2-dma-contig.h>
#include <media/videobuf2-v4l2.h>

#define SUN8I_G2D_NAME			"sun8i-g2d"

#define SUN8I_G2D_MIN_WIDTH		8U
#define SUN8I_G2D_MIN_HEIGHT		8U
#define SUN8I_G2D_MAX_WIDTH		4096U
#define SUN8I_G2D_MAX_HEIGHT		4096U
#define SUN8I_G2D_VSU_MAX_WIDTH		2048U
#define SUN8I_G2D_PITCH_ALIGN		8U
#define SUN8I_G2D_ADDR_ALIGN		4U
#define SUN8I_G2D_JOB_TIMEOUT_MS	200U

/* Register block bases */
#define G2D_TOP_BASE			0x00000
#define G2D_HT_BASE(n)			(0x00100 + (n) * 0x40)
#define G2D_CORE_BASE			0x00300
#define G2D_BLD_BASE			0x00400
#define G2D_V0_BASE			0x00800
#define G2D_UI0_BASE			0x01000
#define G2D_UI1_BASE			0x01800
#define G2D_UI2_BASE			0x02000
#define G2D_WB_BASE			0x03000
#define G2D_VSU_BASE			0x08000
#define G2D_ROT_BASE			0x28000

/* G2D_TOP registers (offset from G2D_TOP_BASE) */
#define G2D_TOP_VER_CTL			0x00
#define G2D_TOP_VER_TIM			0x04
#define G2D_TOP_RESET			0x10
#define G2D_TOP_RESET_CORE		BIT(0)
#define G2D_TOP_RESET_THREAD(n)		BIT(16 + (n) * 4)

#define G2D_TOP_CLK_GATE		0x14
#define G2D_TOP_CLK_GATE_CORE		BIT(0)
#define G2D_TOP_CLK_GATE_THREAD(n)	BIT(16 + (n) * 4)

#define G2D_TOP_MCLK_GATE		0x18
#define G2D_TOP_MCLK_GATE_EN		BIT(0)
#define G2D_TOP_MCLK_MBUS_RST		BIT(16)

#define G2D_TOP_MODE_CTL		0x20
#define G2D_TOP_MODE_RCQ_MASTER		BIT(0)

#define G2D_TOP_CORE_ST			0x28

/* G2D hyper-thread RCQ registers (offset from G2D_HT_BASE(n)) */
#define G2D_HT_IRQ_EN			0x00
#define G2D_HT_IRQ			0x04
#define G2D_HT_IRQ_TASK_END		BIT(0)
#define G2D_HT_IRQ_RCQ_ACCEPT		BIT(4)
#define G2D_HT_IRQ_TIMEOUT		BIT(8)

#define G2D_HT_TO_INFO			0x0c
#define G2D_HT_RCQ_H_LADDR		0x10
#define G2D_HT_RCQ_H_LEN		0x14
#define G2D_HT_RCQ_H_LEN_HADDR_MASK	GENMASK(7, 0)
#define G2D_HT_RCQ_H_LEN_LEN_MASK	GENMASK(31, 16)

#define G2D_HT_RCQ_ATTR			0x18
#define G2D_HT_RCQ_ATTR_CMD_NUM_MASK	GENMASK(7, 0)
#define G2D_HT_RCQ_ATTR_TASK_END_IRQ	BIT(16)

#define G2D_HT_RCQ_UPDATE		0x1c
#define G2D_HT_RCQ_UPDATE_EN		BIT(0)

/* G2D_CORE register bits */
#define G2D_CORE_CTL_MIXER_EN		BIT(0)
#define G2D_CORE_CTL_ROTATE_EN		BIT(4)

/* G2D_ROT control bits */
#define G2D_ROT_CTL_MODE_MASK		GENMASK(1, 0)
#define G2D_ROT_CTL_MODE_COPY_ROT	1U
#define G2D_ROT_CTL_DEGREE_MASK		GENMASK(5, 4)
#define G2D_ROT_CTL_VFLIP		BIT(6)
#define G2D_ROT_CTL_HFLIP		BIT(7)

/* G2D_V0 attribute bits */
#define G2D_OVL_ATTR_EN			BIT(0)
#define G2D_OVL_ATTR_FMT_MASK		GENMASK(13, 8)
#define G2D_OVL_ATTR_GLBALPHA_MASK	GENMASK(31, 24)

/* G2D_VSU control & scaling parameters */
#define G2D_VSU_CTRL_EN			BIT(0)
#define G2D_VSU_CTRL_COEF_SEL		BIT(8)
#define G2D_VSU_CTRL_FILTER_TYPE	BIT(16)
#define G2D_VSU_PHASE_FRAC_BITS		19
#define G2D_VSU_PHASE_REG_SHIFT		1
#define G2D_VSU_PHASE_NUM		32
#define G2D_VSU_CHROMA_PHASE_420	0xfffc0000U

/* G2D_BLD control & CSC bits */
#define G2D_BLD_EN_P0_FCEN		BIT(0)
#define G2D_BLD_EN_P0_EN		BIT(8)
#define G2D_BLD_OUT_ALPHA_YUV		BIT(1)
#define G2D_BLD_CTRL_COPY		0x00010001U
#define G2D_BLD_CTRL_SRCOVER		0x03010301U
#define G2D_BLD_ROP_BYPASS_ALL		0xf0U
#define G2D_BLD_ROP_CH3_IDX0_DEF	0x41000U
#define G2D_BLD_FILL_COLOR_YUV_BLACK	0x00108080U
#define G2D_BLD_CS_CTRL_CSC2_EN		BIT(2)

/* Hardware format IDs (shared by V0, WB, ROT) */
#define G2D_HW_FMT_ARGB8888		0x00
#define G2D_HW_FMT_ABGR8888		0x01
#define G2D_HW_FMT_RGBA8888		0x02
#define G2D_HW_FMT_BGRA8888		0x03
#define G2D_HW_FMT_XRGB8888		0x04
#define G2D_HW_FMT_XBGR8888		0x05
#define G2D_HW_FMT_RGBX8888		0x06
#define G2D_HW_FMT_BGRX8888		0x07
#define G2D_HW_FMT_RGB888		0x08
#define G2D_HW_FMT_BGR888		0x09
#define G2D_HW_FMT_RGB565		0x0a
#define G2D_HW_FMT_YUYV			0x20
#define G2D_HW_FMT_UYVY			0x21
#define G2D_HW_FMT_YVYU			0x22
#define G2D_HW_FMT_VYUY			0x23
#define G2D_HW_FMT_NV16			0x24
#define G2D_HW_FMT_NV61			0x25
#define G2D_HW_FMT_NV12			0x28
#define G2D_HW_FMT_NV21			0x29
#define G2D_HW_FMT_YUV420_PLANAR	0x2a

/* RCQ descriptor layout */
#define G2D_RCQ_ALIGN(x)		ALIGN((x), 32)
#define G2D_RCQ_SLOT_SIZE		4096U

#define G2D_RCQ_HD_LEN_MASK		GENMASK(23, 0)
#define G2D_RCQ_HD_HADDR_MASK		GENMASK(31, 24)
#define G2D_RCQ_HD_DIRTY		BIT(0)

struct sun8i_g2d_rcq_head {
	u32 low_addr;
	u32 dw0;
	u32 dirty;
	u32 reg_offset;
} __packed;

static_assert(sizeof(struct sun8i_g2d_rcq_head) == 16);

/* Hardware register block mirrors written via RCQ */
struct sun8i_g2d_core_reg {
	u32 core_ctl;
};

static_assert(sizeof(struct sun8i_g2d_core_reg) == 0x04);

struct sun8i_g2d_ovl_v_reg {
	u32 ovl_attr;
	u32 ovl_mem;
	u32 ovl_mem_coor;
	u32 ovl_mem_pitch0;
	u32 ovl_mem_pitch1;
	u32 ovl_mem_pitch2;
	u32 ovl_mem_low_addr0;
	u32 ovl_mem_low_addr1;
	u32 ovl_mem_low_addr2;
	u32 ovl_fill_color;
	u32 ovl_mem_high_addr;
	u32 ovl_winsize;
	u32 hor_down_sample0;
	u32 hor_down_sample1;
	u32 ver_down_sample0;
	u32 ver_down_sample1;
	u32 hor_down_sample_phase;
	u32 ver_down_sample_phase;
	u32 alpha_step;
	u32 red_step;
	u32 green_step;
	u32 blue_step;
};

static_assert(sizeof(struct sun8i_g2d_ovl_v_reg) == 0x58);

struct sun8i_g2d_ovl_u_reg {
	u32 ovl_attr;
	u32 ovl_mem;
	u32 ovl_mem_coor;
	u32 ovl_mem_pitch0;
	u32 ovl_mem_low_addr0;
	u32 ovl_fill_color;
	u32 ovl_mem_high_addr;
	u32 ovl_winsize;
	u32 alpha_step;
	u32 red_step;
	u32 green_step;
	u32 blue_step;
};

static_assert(sizeof(struct sun8i_g2d_ovl_u_reg) == 0x30);

struct sun8i_g2d_vsu_reg {
	u32 vs_ctrl;
	u32 res0[15];
	u32 out_size;
	u32 glb_alpha;
	u32 res1[14];
	u32 y_ch_size;
	u32 res2;
	u32 y_hor_step;
	u32 y_ver_step;
	u32 y_hor_phase;
	u32 res3;
	u32 y_ver_phase;
	u32 res4[9];
	u32 c_ch_size;
	u32 res5;
	u32 c_hor_step;
	u32 c_ver_step;
	u32 c_hor_phase;
	u32 res6;
	u32 c_ver_phase;
	u32 res7[73];
	u32 y_hor_filter_coef[32];
	u32 res8[32];
	u32 y_ver_filter_coef[32];
	u32 res9[32];
	u32 c_hor_filter_coef[32];
};

static_assert(sizeof(struct sun8i_g2d_vsu_reg) == 0x480);

struct sun8i_g2d_bld_reg {
	u32 bld_en_ctrl;
	u32 res0[3];
	u32 bld_fill_color[2];
	u32 res1[2];
	u32 mem_size[2];
	u32 res2[2];
	u32 mem_coor[2];
	u32 res3[2];
	u32 premulti_ctrl;
	u32 bld_background_color;
	u32 out_size;
	u32 bld_ctrl;
	u32 color_key;
	u32 color_key_cfg;
	u32 color_key_max;
	u32 color_key_min;
	u32 out_color;
	u32 res4[7];
	u32 rop_ctrl;
	u32 ch3_index0;
	u32 ch3_index1;
	u32 res5[29];
	u32 cs_ctrl;
	u32 res6[3];
	u32 csc0[12];
	u32 csc1[12];
	u32 csc2[12];
};

static_assert(sizeof(struct sun8i_g2d_bld_reg) == 0x1a0);

struct sun8i_g2d_wb_reg {
	u32 wb_attr;
	u32 data_size;
	u32 pitch0;
	u32 pitch1;
	u32 pitch2;
	u32 laddr0;
	u32 haddr0;
	u32 laddr1;
	u32 haddr1;
	u32 laddr2;
	u32 haddr2;
};

static_assert(sizeof(struct sun8i_g2d_wb_reg) == 0x2c);

struct sun8i_g2d_rot_reg {
	u32 rot_ctrl;
	u32 rot_int;
	u32 time_ctrl;
	u32 res0[5];
	u32 in_fmt;
	u32 in_size;
	u32 res1[2];
	u32 in_pitch0;
	u32 in_pitch1;
	u32 in_pitch2;
	u32 res2;
	u32 in_laddr0;
	u32 in_haddr0;
	u32 in_laddr1;
	u32 in_haddr1;
	u32 in_laddr2;
	u32 in_haddr2;
	u32 res3[11];
	u32 out_size;
	u32 res4[2];
	u32 out_pitch0;
	u32 out_pitch1;
	u32 out_pitch2;
	u32 res5;
	u32 out_laddr0;
	u32 out_haddr0;
	u32 out_laddr1;
	u32 out_haddr1;
	u32 out_laddr2;
	u32 out_haddr2;
	u32 rand_in_ctrl;
	u32 rand_in_clk;
	u32 rand_out_ctrl;
	u32 rand_out_clk;
	u32 lbc_enc_ctl;
	u32 lbc_ctl;
	u32 lbc_dec_ctl;
	u32 lbc_cmp_idle_ctl;
};

static_assert(sizeof(struct sun8i_g2d_rot_reg) == 0xd8);

#define G2D_ROT_FRAME_BLOCKS		2U
#define G2D_ROT_FRAME_SIZE		(G2D_ROT_FRAME_BLOCKS * 16 + \
					 G2D_RCQ_ALIGN(sizeof(struct sun8i_g2d_core_reg)) + \
					 G2D_RCQ_ALIGN(sizeof(struct sun8i_g2d_rot_reg)))

#define G2D_MIXER_FRAME_BLOCKS		8U
#define G2D_MIXER_FRAME_SIZE		(G2D_MIXER_FRAME_BLOCKS * 16 + \
					 G2D_RCQ_ALIGN(sizeof(struct sun8i_g2d_core_reg)) + \
					 G2D_RCQ_ALIGN(sizeof(struct sun8i_g2d_ovl_v_reg)) + \
					 3 * G2D_RCQ_ALIGN(sizeof(struct sun8i_g2d_ovl_u_reg)) + \
					 G2D_RCQ_ALIGN(sizeof(struct sun8i_g2d_vsu_reg)) + \
					 G2D_RCQ_ALIGN(sizeof(struct sun8i_g2d_bld_reg)) + \
					 G2D_RCQ_ALIGN(sizeof(struct sun8i_g2d_wb_reg)))

static_assert(G2D_ROT_FRAME_SIZE == 0x120);
static_assert(G2D_MIXER_FRAME_SIZE == 0x820);
static_assert(G2D_MIXER_FRAME_SIZE <= G2D_RCQ_SLOT_SIZE);

struct sun8i_g2d_fmt {
	u32 fourcc;
	u8 hw_fmt;
	u8 planes;
	u8 bpp[3];
	u8 hsub;
	u8 vsub;
	bool is_yuv;
	bool swap_uv_planes;
	bool can_wb;
};

struct sun8i_g2d_rcq_slot {
	void *vaddr;
	dma_addr_t paddr;
	u32 size;
	u32 header_len;
	u32 frame_cnt;
};

struct sun8i_g2d_job {
	dma_addr_t src_dma;
	dma_addr_t dst_dma;
	const struct sun8i_g2d_fmt *src_fmt;
	const struct sun8i_g2d_fmt *dst_fmt;
	struct v4l2_pix_format src_pix;
	struct v4l2_pix_format dst_pix;
	struct v4l2_rect src_crop;
	struct v4l2_rect dst_compose;
	u32 rotate;
	bool hflip;
	bool vflip;
	u32 bg_color;
};

struct sun8i_g2d_dev {
	struct device *dev;
	struct v4l2_device v4l2_dev;
	struct video_device vfd;
	struct v4l2_m2m_dev *m2m_dev;

	void __iomem *base;
	int irq;
	struct clk *bus_clk;
	struct clk *mod_clk;
	struct reset_control *g2d_rst;
	struct reset_control *vo_rst;
	unsigned int thread_id;

	struct mutex dev_mutex; /* Serializes V4L2/vb2 file operations */
	spinlock_t lock; /* Protects hardware submit, IRQ state, and job params */
	struct sun8i_g2d_rcq_slot rcq;
	struct delayed_work timeout_work;
	unsigned long job_deadline;
	struct sun8i_g2d_ctx *curr_ctx;
	bool job_running;
};

struct sun8i_g2d_ctx {
	struct v4l2_fh fh;
	struct sun8i_g2d_dev *dev;

	struct v4l2_pix_format src_fmt;
	struct v4l2_pix_format dst_fmt;
	struct v4l2_rect src_crop;
	struct v4l2_rect dst_compose;

	struct v4l2_ctrl_handler ctrl_handler;
	u32 rotate;
	bool hflip;
	bool vflip;
	u32 bg_color;
};

const struct sun8i_g2d_fmt *sun8i_g2d_find_format(u32 pixelformat);
int sun8i_g2d_enum_fmt(struct v4l2_fmtdesc *f, bool capture);

void sun8i_g2d_hw_enable(struct sun8i_g2d_dev *dev);
void sun8i_g2d_hw_disable(struct sun8i_g2d_dev *dev);
void sun8i_g2d_hw_reset_core(struct sun8i_g2d_dev *dev);
void sun8i_g2d_hw_reset_thread(struct sun8i_g2d_dev *dev);
void sun8i_g2d_hw_submit(struct sun8i_g2d_dev *dev);
int sun8i_g2d_build_rot_frame(struct sun8i_g2d_rcq_slot *slot,
			      const struct sun8i_g2d_job *job);
int sun8i_g2d_build_mixer_frame(struct sun8i_g2d_rcq_slot *slot,
				const struct sun8i_g2d_job *job);

#endif /* _SUN8I_G2D_H_ */
