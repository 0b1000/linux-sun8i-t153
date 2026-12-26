// SPDX-License-Identifier: GPL-2.0
/*
 * Allwinner T153 (sun8i-t153) G2D200 hardware & RCQ builders
 */

#include <linux/align.h>
#include <linux/bitfield.h>
#include <linux/io.h>
#include <linux/math.h>
#include <linux/math64.h>
#include <linux/minmax.h>
#include <linux/string.h>
#include <linux/videodev2.h>
#include <linux/wordpart.h>

#include "sun8i-g2d.h"

/*
 * Format mapping matches Allwinner DE2/G2D200 hardware byte order on LE ARM.
 * Note that V4L2 names 32-bit formats in MSB-to-LSB byte order, opposite to
 * DRM_FORMAT_* (e.g. V4L2_PIX_FMT_ABGR32 == 'AR24' == DRM_FORMAT_ARGB8888).
 */
static const struct sun8i_g2d_fmt sun8i_g2d_formats[] = {
	{
		.fourcc = V4L2_PIX_FMT_ABGR32,	/* AR24 / DRM ARGB8888 */
		.hw_fmt = G2D_HW_FMT_ARGB8888,
		.planes = 1,
		.bpp = { 4, 0, 0 },
		.hsub = 1,
		.vsub = 1,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_RGBA32,	/* AB24 / DRM ABGR8888 */
		.hw_fmt = G2D_HW_FMT_ABGR8888,
		.planes = 1,
		.bpp = { 4, 0, 0 },
		.hsub = 1,
		.vsub = 1,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_BGRA32,	/* RA24 / DRM RGBA8888 */
		.hw_fmt = G2D_HW_FMT_RGBA8888,
		.planes = 1,
		.bpp = { 4, 0, 0 },
		.hsub = 1,
		.vsub = 1,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_ARGB32,	/* BA24 / DRM BGRA8888 */
		.hw_fmt = G2D_HW_FMT_BGRA8888,
		.planes = 1,
		.bpp = { 4, 0, 0 },
		.hsub = 1,
		.vsub = 1,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_XBGR32,	/* XR24 / DRM XRGB8888 */
		.hw_fmt = G2D_HW_FMT_XRGB8888,
		.planes = 1,
		.bpp = { 4, 0, 0 },
		.hsub = 1,
		.vsub = 1,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_RGBX32,	/* XB24 / DRM XBGR8888 */
		.hw_fmt = G2D_HW_FMT_XBGR8888,
		.planes = 1,
		.bpp = { 4, 0, 0 },
		.hsub = 1,
		.vsub = 1,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_BGRX32,	/* RX24 / DRM RGBX8888 */
		.hw_fmt = G2D_HW_FMT_RGBX8888,
		.planes = 1,
		.bpp = { 4, 0, 0 },
		.hsub = 1,
		.vsub = 1,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_XRGB32,	/* BX24 / DRM BGRX8888 */
		.hw_fmt = G2D_HW_FMT_BGRX8888,
		.planes = 1,
		.bpp = { 4, 0, 0 },
		.hsub = 1,
		.vsub = 1,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_BGR24,	/* BGR3 / DRM RGB888 */
		.hw_fmt = G2D_HW_FMT_RGB888,
		.planes = 1,
		.bpp = { 3, 0, 0 },
		.hsub = 1,
		.vsub = 1,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_RGB24,	/* RGB3 / DRM BGR888 */
		.hw_fmt = G2D_HW_FMT_BGR888,
		.planes = 1,
		.bpp = { 3, 0, 0 },
		.hsub = 1,
		.vsub = 1,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_RGB565,
		.hw_fmt = G2D_HW_FMT_RGB565,
		.planes = 1,
		.bpp = { 2, 0, 0 },
		.hsub = 1,
		.vsub = 1,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_YUYV,
		.hw_fmt = G2D_HW_FMT_YUYV,
		.planes = 1,
		.bpp = { 2, 0, 0 },
		.hsub = 2,
		.vsub = 1,
		.is_yuv = true,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_UYVY,
		.hw_fmt = G2D_HW_FMT_UYVY,
		.planes = 1,
		.bpp = { 2, 0, 0 },
		.hsub = 2,
		.vsub = 1,
		.is_yuv = true,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_YVYU,
		.hw_fmt = G2D_HW_FMT_YVYU,
		.planes = 1,
		.bpp = { 2, 0, 0 },
		.hsub = 2,
		.vsub = 1,
		.is_yuv = true,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_VYUY,
		.hw_fmt = G2D_HW_FMT_VYUY,
		.planes = 1,
		.bpp = { 2, 0, 0 },
		.hsub = 2,
		.vsub = 1,
		.is_yuv = true,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_NV16,
		.hw_fmt = G2D_HW_FMT_NV16,
		.planes = 2,
		.bpp = { 1, 2, 0 },
		.hsub = 2,
		.vsub = 1,
		.is_yuv = true,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_NV61,
		.hw_fmt = G2D_HW_FMT_NV61,
		.planes = 2,
		.bpp = { 1, 2, 0 },
		.hsub = 2,
		.vsub = 1,
		.is_yuv = true,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_NV12,
		.hw_fmt = G2D_HW_FMT_NV12,
		.planes = 2,
		.bpp = { 1, 2, 0 },
		.hsub = 2,
		.vsub = 2,
		.is_yuv = true,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_NV21,
		.hw_fmt = G2D_HW_FMT_NV21,
		.planes = 2,
		.bpp = { 1, 2, 0 },
		.hsub = 2,
		.vsub = 2,
		.is_yuv = true,
		.can_wb = true,
	}, {
		.fourcc = V4L2_PIX_FMT_YUV420,
		.hw_fmt = G2D_HW_FMT_YUV420_PLANAR,
		.planes = 3,
		.bpp = { 1, 1, 1 },
		.hsub = 2,
		.vsub = 2,
		.is_yuv = true,
		.can_wb = true,
	},
};

/*
 * 4-tap Lanczos2 FIR table (15 zoom levels x 32 phases), matching
 * drivers/gpu/drm/sun4i/sun8i_vi_scaler.c lan2coefftab32[].
 */
static const u32 sun8i_g2d_lan2_coeff[480] = {
	0x00004000, 0x000140ff, 0x00033ffe, 0x00043ffd,
	0x00063efc, 0xff083dfc, 0x000a3bfb, 0xff0d39fb,
	0xff0f37fb, 0xff1136fa, 0xfe1433fb, 0xfe1631fb,
	0xfd192ffb, 0xfd1c2cfb, 0xfd1f29fb, 0xfc2127fc,
	0xfc2424fc, 0xfc2721fc, 0xfb291ffd, 0xfb2c1cfd,
	0xfb2f19fd, 0xfb3116fe, 0xfb3314fe, 0xfa3611ff,
	0xfb370fff, 0xfb390dff, 0xfb3b0a00, 0xfc3d08ff,
	0xfc3e0600, 0xfd3f0400, 0xfe3f0300, 0xff400100,

	0xff053804, 0xff063803, 0xff083801, 0xff093701,
	0xff0a3700, 0xff0c3500, 0xff0e34ff, 0xff1033fe,
	0xff1232fd, 0xfe1431fd, 0xfe162ffd, 0xfe182dfd,
	0xfd1b2cfc, 0xfd1d2afc, 0xfd1f28fc, 0xfd2126fc,
	0xfd2323fd, 0xfc2621fd, 0xfc281ffd, 0xfc2a1dfd,
	0xfc2c1bfd, 0xfd2d18fe, 0xfd2f16fe, 0xfd3114fe,
	0xfd3212ff, 0xfe3310ff, 0xff340eff, 0x00350cff,
	0x00360a00, 0x01360900, 0x02370700, 0x03370600,

	0xff083207, 0xff093206, 0xff0a3205, 0xff0c3203,
	0xff0d3103, 0xff0e3102, 0xfe113001, 0xfe132f00,
	0xfe142e00, 0xfe162dff, 0xfe182bff, 0xfe192aff,
	0xfe1b29fe, 0xfe1d27fe, 0xfe1f25fe, 0xfd2124fe,
	0xfe2222fe, 0xfe2421fd, 0xfe251ffe, 0xfe271dfe,
	0xfe291bfe, 0xff2a19fe, 0xff2b18fe, 0xff2d16fe,
	0x002e14fe, 0x002f12ff, 0x013010ff, 0x02300fff,
	0x03310dff, 0x04310cff, 0x05310a00, 0x06310900,

	0xff0a2e09, 0xff0b2e08, 0xff0c2e07, 0xff0e2d06,
	0xff0f2d05, 0xff102d04, 0xff122c03, 0xfe142c02,
	0xfe152b02, 0xfe172a01, 0xfe182901, 0xfe1a2800,
	0xfe1b2700, 0xfe1d2500, 0xff1e24ff, 0xfe2023ff,
	0xff2121ff, 0xff2320fe, 0xff241eff, 0x00251dfe,
	0x00261bff, 0x00281afe, 0x012818ff, 0x012a16ff,
	0x022a15ff, 0x032b13ff, 0x032c12ff, 0x052c10ff,
	0x052d0fff, 0x062d0d00, 0x072d0c00, 0x082d0b00,

	0xff0c2a0b, 0xff0d2a0a, 0xff0e2a09, 0xff0f2a08,
	0xff102a07, 0xff112a06, 0xff132905, 0xff142904,
	0xff162803, 0xff172703, 0xff182702, 0xff1a2601,
	0xff1b2501, 0xff1c2401, 0xff1e2300, 0xff1f2200,
	0x00202000, 0x00211f00, 0x01221d00, 0x01231c00,
	0x01251bff, 0x02251aff, 0x032618ff, 0x032717ff,
	0x042815ff, 0x052814ff, 0x052913ff, 0x06291100,
	0x072a10ff, 0x082a0e00, 0x092a0d00, 0x0a2a0c00,

	0xff0d280c, 0xff0e280b, 0xff0f280a, 0xff102809,
	0xff112808, 0xff122708, 0xff142706, 0xff152705,
	0xff162605, 0xff172604, 0xff192503, 0xff1a2403,
	0x001b2302, 0x001c2202, 0x001d2201, 0x001e2101,
	0x011f1f01, 0x01211e00, 0x01221d00, 0x02221c00,
	0x02231b00, 0x03241900, 0x04241800, 0x04251700,
	0x052616ff, 0x06261400, 0x072713ff, 0x08271100,
	0x08271100, 0x09271000, 0x0a280e00, 0x0b280d00,

	0xff0e260d, 0xff0f260c, 0xff10260b, 0xff11260a,
	0xff122609, 0xff132608, 0xff142508, 0xff152507,
	0x00152506, 0x00172405, 0x00182305, 0x00192304,
	0x001b2203, 0x001c2103, 0x011d2002, 0x011d2002,
	0x011f1f01, 0x021f1e01, 0x02201d01, 0x03211c00,
	0x03221b00, 0x04221a00, 0x04231801, 0x05241700,
	0x06241600, 0x07241500, 0x08251300, 0x09251200,
	0x09261100, 0x0a261000, 0x0b260f00, 0x0c260e00,

	0xff0e250e, 0xff0f250d, 0xff10250c, 0xff11250b,
	0x0011250a, 0x00132409, 0x00142408, 0x00152407,
	0x00162307, 0x00172306, 0x00182206, 0x00192205,
	0x011a2104, 0x011b2004, 0x011c2003, 0x021c1f03,
	0x021e1e02, 0x031e1d02, 0x03201c01, 0x04201b01,
	0x04211a01, 0x05221900, 0x05221801, 0x06231700,
	0x07231600, 0x07241500, 0x08241400, 0x09241300,
	0x0a241200, 0x0b241100, 0x0c241000, 0x0d240f00,

	0x000e240e, 0x000f240d, 0x0010240c, 0x0011240b,
	0x0013230a, 0x0013230a, 0x00142309, 0x00152308,
	0x00162208, 0x00172207, 0x01182106, 0x01192105,
	0x011a2005, 0x021b1f04, 0x021b1f04, 0x021d1e03,
	0x031d1d03, 0x031e1d02, 0x041e1c02, 0x041f1b02,
	0x05201a01, 0x05211901, 0x06211801, 0x07221700,
	0x07221601, 0x08231500, 0x09231400, 0x0a231300,
	0x0a231300, 0x0b231200, 0x0c231100, 0x0d231000,

	0x000f220f, 0x0010220e, 0x0011220d, 0x0012220c,
	0x0013220b, 0x0013220b, 0x0015210a, 0x0015210a,
	0x01162108, 0x01172008, 0x01182007, 0x02191f06,
	0x02191f06, 0x021a1e06, 0x031a1e05, 0x031c1d04,
	0x041c1c04, 0x041d1c03, 0x051d1b03, 0x051e1a03,
	0x061f1902, 0x061f1902, 0x07201801, 0x08201701,
	0x08211601, 0x09211501, 0x0a211500, 0x0b211400,
	0x0b221300, 0x0c221200, 0x0d221100, 0x0e221000,

	0x0010210f, 0x0011210e, 0x0011210e, 0x0012210d,
	0x0013210c, 0x0014200c, 0x0114200b, 0x0115200a,
	0x01161f0a, 0x01171f09, 0x02171f08, 0x02181e08,
	0x03181e07, 0x031a1d06, 0x031a1d06, 0x041b1c05,
	0x041c1c04, 0x051c1b04, 0x051d1a04, 0x061d1a03,
	0x071d1903, 0x071e1803, 0x081e1802, 0x081f1702,
	0x091f1602, 0x0a201501, 0x0b1f1501, 0x0b201401,
	0x0c211300, 0x0d211200, 0x0e201200, 0x0e211100,

	0x00102010, 0x0011200f, 0x0012200e, 0x0013200d,
	0x0013200d, 0x01141f0c, 0x01151f0b, 0x01151f0b,
	0x01161f0a, 0x02171e09, 0x02171e09, 0x03181d08,
	0x03191d07, 0x03191d07, 0x041a1c06, 0x041b1c05,
	0x051b1b05, 0x051c1b04, 0x061c1a04, 0x071d1903,
	0x071d1903, 0x081d1803, 0x081e1703, 0x091e1702,
	0x0a1f1601, 0x0a1f1502, 0x0b1f1501, 0x0c1f1401,
	0x0d201300, 0x0d201300, 0x0e201200, 0x0f201100,

	0x00102010, 0x0011200f, 0x00121f0f, 0x00131f0e,
	0x00141f0d, 0x01141f0c, 0x01141f0c, 0x01151e0c,
	0x02161e0a, 0x02171e09, 0x03171d09, 0x03181d08,
	0x03181d08, 0x04191c07, 0x041a1c06, 0x051a1b06,
	0x051b1b05, 0x061b1a05, 0x061c1a04, 0x071c1904,
	0x081c1903, 0x081d1803, 0x091d1703, 0x091e1702,
	0x0a1e1602, 0x0b1e1502, 0x0c1e1501, 0x0c1f1401,
	0x0d1f1400, 0x0e1f1300, 0x0e1f1201, 0x0f1f1200,

	0x00111e11, 0x00121e10, 0x00131e0f, 0x00131e0f,
	0x01131e0e, 0x01141d0e, 0x02151d0c, 0x02151d0c,
	0x02161d0b, 0x03161c0b, 0x03171c0a, 0x04171c09,
	0x04181b09, 0x05181b08, 0x05191b07, 0x06191a07,
	0x061a1a06, 0x071a1906, 0x071b1905, 0x081b1805,
	0x091b1804, 0x091c1704, 0x0a1c1703, 0x0a1c1604,
	0x0b1d1602, 0x0c1d1502, 0x0c1d1502, 0x0d1d1402,
	0x0e1d1401, 0x0e1e1301, 0x0f1e1300, 0x101e1200,

	0x00111e11, 0x00121e10, 0x00131d10, 0x01131d0f,
	0x01141d0e, 0x01141d0e, 0x02151c0d, 0x02151c0d,
	0x03161c0b, 0x03161c0b, 0x04171b0a, 0x04171b0a,
	0x05171b09, 0x05181a09, 0x06181a08, 0x06191a07,
	0x07191907, 0x071a1906, 0x081a1806, 0x081a1806,
	0x091a1805, 0x0a1b1704, 0x0a1b1704, 0x0b1c1603,
	0x0b1c1603, 0x0c1c1503, 0x0d1c1502, 0x0d1d1402,
	0x0e1d1401, 0x0f1d1301, 0x0f1d1301, 0x101e1200,
};

static const u32 sun8i_g2d_linear_coeff[32] = {
	0x00004000, 0x00023e00, 0x00043c00, 0x00063a00,
	0x00083800, 0x000a3600, 0x000c3400, 0x000e3200,
	0x00103000, 0x00122e00, 0x00142c00, 0x00162a00,
	0x00182800, 0x001a2600, 0x001c2400, 0x001e2200,
	0x00202000, 0x00221e00, 0x00241c00, 0x00261a00,
	0x00281800, 0x002a1600, 0x002c1400, 0x002e1200,
	0x00301000, 0x00320e00, 0x00340c00, 0x00360a00,
	0x00380800, 0x003a0600, 0x003c0400, 0x003e0200,
};

/*
 * Two's-complement Q10 CSC matrices: [is_709][src_limited][dst_limited][12].
 * Matches drivers/gpu/drm/sun4i/sun8i_csc.c yuv2rgb[] for limit/full -> full
 * and fixes vendor range-label swaps and the BT.709 full-range offset typo.
 */
static const u32 sun8i_g2d_csc_rgb2yuv[2][2][2][12] = {
	[0] = { /* BT.601 */
		[0] = { /* src full */
			[0] = { /* dst full */
				0x00000132, 0x00000259, 0x00000075, 0x00000000,
				0xffffff53, 0xfffffead, 0x00000200, 0x00020000,
				0x00000200, 0xfffffe53, 0xffffffad, 0x00020000,
			},
			[1] = { /* dst limited */
				0x00000107, 0x00000204, 0x00000064, 0x00004000,
				0xffffff68, 0xfffffed6, 0x000001c2, 0x00020000,
				0x000001c2, 0xfffffe87, 0xffffffb7, 0x00020000,
			},
		},
		[1] = { /* src limited */
			[0] = { /* dst full */
				0x00000165, 0x000002bc, 0x00000088, 0xffffb57b,
				0xffffff37, 0xfffffe75, 0x00000254, 0x00020000,
				0x00000254, 0xfffffe0d, 0xffffff9f, 0x00020000,
			},
			[1] = { /* dst limited */
				0x00000132, 0x00000259, 0x00000075, 0x00000000,
				0xffffff4f, 0xfffffea5, 0x0000020c, 0x00020000,
				0x0000020c, 0xfffffe49, 0xffffffab, 0x00020000,
			},
		},
	},
	[1] = { /* BT.709 */
		[0] = { /* src full */
			[0] = { /* dst full */
				0x000000da, 0x000002dc, 0x0000004a, 0x00000000,
				0xffffff8b, 0xfffffe75, 0x00000200, 0x00020000,
				0x00000200, 0xfffffe2f, 0xffffffd1, 0x00020000,
			},
			[1] = { /* dst limited */
				0x000000bb, 0x00000275, 0x0000003f, 0x00004000,
				0xffffff99, 0xfffffea5, 0x000001c2, 0x00020000,
				0x000001c2, 0xfffffe67, 0xffffffd7, 0x00020000,
			},
		},
		[1] = { /* src limited */
			[0] = { /* dst full */
				0x000000fd, 0x00000355, 0x00000056, 0xffffb57b,
				0xffffff77, 0xfffffe34, 0x00000254, 0x00020000,
				0x00000254, 0xfffffde3, 0xffffffc9, 0x00020000,
			},
			[1] = { /* dst limited */
				0x000000da, 0x000002dc, 0x0000004a, 0x00000000,
				0xffffff88, 0xfffffe6c, 0x0000020c, 0x00020000,
				0x0000020c, 0xfffffe24, 0xffffffd0, 0x00020000,
			},
		},
	},
};

static const u32 sun8i_g2d_csc_yuv2rgb[2][2][2][12] = {
	[0] = { /* BT.601 */
		[0] = { /* src full */
			[0] = { /* dst full */
				0x00000400, 0x00000000, 0x0000059c, 0xfffd322d,
				0x00000400, 0xfffffea0, 0xfffffd25, 0x00021dd6,
				0x00000400, 0x00000717, 0x00000000, 0xfffc74bc,
			},
			[1] = { /* dst limited */
				0x0000036f, 0x00000000, 0x000004d1, 0xfffdd784,
				0x0000036f, 0xfffffed1, 0xfffffd8c, 0x00021157,
				0x0000036f, 0x00000616, 0x00000000, 0xfffd34d2,
			},
		},
		[1] = { /* src limited */
			[0] = { /* dst full */
				0x000004a8, 0x00000000, 0x00000662, 0xfffc8450,
				0x000004a8, 0xfffffe6f, 0xfffffcc0, 0x00021e4d,
				0x000004a8, 0x00000812, 0x00000000, 0xfffbaca8,
			},
			[1] = { /* dst limited */
				0x00000400, 0x00000000, 0x0000057c, 0xfffd4233,
				0x00000400, 0xfffffea7, 0xfffffd35, 0x000211be,
				0x00000400, 0x000006ee, 0x00000000, 0xfffc88fd,
			},
		},
	},
	[1] = { /* BT.709 */
		[0] = { /* src full */
			[0] = { /* dst full */
				0x00000400, 0x00000000, 0x0000064d, 0xfffcd9b4,
				0x00000400, 0xffffff40, 0xfffffe21, 0x00014f97,
				0x00000400, 0x0000076c, 0x00000000, 0xfffc49ef,
			},
			[1] = { /* dst limited */
				0x0000036f, 0x00000000, 0x00000569, 0xfffd8b88,
				0x0000036f, 0xffffff5b, 0xfffffe64, 0x00016036,
				0x0000036f, 0x00000660, 0x00000000, 0xfffd100f,
			},
		},
		[1] = { /* src limited */
			[0] = { /* dst full */
				0x000004a8, 0x00000000, 0x0000072c, 0xfffc1f99,
				0x000004a8, 0xffffff26, 0xfffffdde, 0x00013383,
				0x000004a8, 0x00000873, 0x00000000, 0xfffb7bee,
			},
			[1] = { /* dst limited */
				0x00000400, 0x00000000, 0x00000629, 0xfffcebb3,
				0x00000400, 0xffffff44, 0xfffffe2b, 0x00014819,
				0x00000400, 0x00000742, 0x00000000, 0xfffc5f24,
			},
		},
	},
};

const struct sun8i_g2d_fmt *sun8i_g2d_find_format(u32 pixelformat)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(sun8i_g2d_formats); i++) {
		if (sun8i_g2d_formats[i].fourcc == pixelformat)
			return &sun8i_g2d_formats[i];
	}

	return NULL;
}

int sun8i_g2d_enum_fmt(struct v4l2_fmtdesc *f, bool capture)
{
	unsigned int i, idx = 0;

	for (i = 0; i < ARRAY_SIZE(sun8i_g2d_formats); i++) {
		if (capture && !sun8i_g2d_formats[i].can_wb)
			continue;

		if (idx == f->index) {
			f->pixelformat = sun8i_g2d_formats[i].fourcc;
			if (capture)
				f->flags = V4L2_FMT_FLAG_CSC_COLORSPACE |
					   V4L2_FMT_FLAG_CSC_YCBCR_ENC |
					   V4L2_FMT_FLAG_CSC_QUANTIZATION;
			return 0;
		}
		idx++;
	}

	return -EINVAL;
}

void sun8i_g2d_hw_enable(struct sun8i_g2d_dev *dev)
{
	unsigned int t = dev->thread_id;

	writel(G2D_TOP_CLK_GATE_CORE | G2D_TOP_CLK_GATE_THREAD(t),
	       dev->base + G2D_TOP_BASE + G2D_TOP_CLK_GATE);
	writel(G2D_TOP_MCLK_GATE_EN | G2D_TOP_MCLK_MBUS_RST,
	       dev->base + G2D_TOP_BASE + G2D_TOP_MCLK_GATE);
	writel(G2D_TOP_RESET_CORE | G2D_TOP_RESET_THREAD(t),
	       dev->base + G2D_TOP_BASE + G2D_TOP_RESET);
	writel(G2D_TOP_MODE_RCQ_MASTER,
	       dev->base + G2D_TOP_BASE + G2D_TOP_MODE_CTL);
}

void sun8i_g2d_hw_disable(struct sun8i_g2d_dev *dev)
{
	writel(0, dev->base + G2D_HT_BASE(dev->thread_id) + G2D_HT_IRQ_EN);
	writel(0, dev->base + G2D_TOP_BASE + G2D_TOP_RESET);
	writel(0, dev->base + G2D_TOP_BASE + G2D_TOP_MCLK_GATE);
	writel(0, dev->base + G2D_TOP_BASE + G2D_TOP_CLK_GATE);
}

void sun8i_g2d_hw_reset_core(struct sun8i_g2d_dev *dev)
{
	u32 val = readl(dev->base + G2D_TOP_BASE + G2D_TOP_RESET);
	u32 mask = G2D_TOP_RESET_CORE | G2D_TOP_RESET_THREAD(dev->thread_id);

	writel(val & ~mask, dev->base + G2D_TOP_BASE + G2D_TOP_RESET);
	writel(val | mask, dev->base + G2D_TOP_BASE + G2D_TOP_RESET);
}

void sun8i_g2d_hw_reset_thread(struct sun8i_g2d_dev *dev)
{
	u32 val = readl(dev->base + G2D_TOP_BASE + G2D_TOP_RESET);
	u32 mask = G2D_TOP_RESET_THREAD(dev->thread_id);

	writel(val & ~mask, dev->base + G2D_TOP_BASE + G2D_TOP_RESET);
	writel(val | mask, dev->base + G2D_TOP_BASE + G2D_TOP_RESET);
}

void sun8i_g2d_hw_submit(struct sun8i_g2d_dev *dev)
{
	void __iomem *ht = dev->base + G2D_HT_BASE(dev->thread_id);
	u32 hlen_reg, attr_reg;

	writel(G2D_HT_IRQ_TASK_END | G2D_HT_IRQ_RCQ_ACCEPT | G2D_HT_IRQ_TIMEOUT,
	       ht + G2D_HT_IRQ);
	writel(G2D_HT_IRQ_TASK_END | G2D_HT_IRQ_TIMEOUT, ht + G2D_HT_IRQ_EN);

	writel(lower_32_bits(dev->rcq.paddr), ht + G2D_HT_RCQ_H_LADDR);
	hlen_reg = FIELD_PREP(G2D_HT_RCQ_H_LEN_LEN_MASK, dev->rcq.header_len) |
		   FIELD_PREP(G2D_HT_RCQ_H_LEN_HADDR_MASK,
			      upper_32_bits(dev->rcq.paddr) & 0xff);
	writel(hlen_reg, ht + G2D_HT_RCQ_H_LEN);

	attr_reg = G2D_HT_RCQ_ATTR_TASK_END_IRQ |
		   FIELD_PREP(G2D_HT_RCQ_ATTR_CMD_NUM_MASK,
			      dev->rcq.frame_cnt - 1);
	writel(attr_reg, ht + G2D_HT_RCQ_ATTR);
	writel(G2D_HT_RCQ_UPDATE_EN, ht + G2D_HT_RCQ_UPDATE);
}

static void sun8i_g2d_rcq_set_head(struct sun8i_g2d_rcq_head *hd,
				   dma_addr_t paddr, u32 len, u32 reg_offset)
{
	hd->low_addr = lower_32_bits(paddr);
	hd->dw0 = FIELD_PREP(G2D_RCQ_HD_LEN_MASK, len) |
		  FIELD_PREP(G2D_RCQ_HD_HADDR_MASK,
			     upper_32_bits(paddr) & 0xff);
	hd->dirty = G2D_RCQ_HD_DIRTY;
	hd->reg_offset = reg_offset;
}

static void sun8i_g2d_calc_planes(dma_addr_t base,
				  const struct v4l2_pix_format *pix,
				  const struct sun8i_g2d_fmt *fmt,
				  const struct v4l2_rect *rect,
				  dma_addr_t addr[3], u32 pitch[3])
{
	dma_addr_t cur = base;
	unsigned int i;

	addr[0] = 0;
	addr[1] = 0;
	addr[2] = 0;
	pitch[0] = 0;
	pitch[1] = 0;
	pitch[2] = 0;

	for (i = 0; i < fmt->planes; i++) {
		u32 p_pitch, p_size, x, y;

		if (i == 0) {
			p_pitch = pix->bytesperline;
			p_size = p_pitch * pix->height;
			x = rect ? rect->left : 0;
			y = rect ? rect->top : 0;
		} else {
			p_pitch = pix->bytesperline * fmt->bpp[i] / fmt->hsub;
			p_size = p_pitch * (pix->height / fmt->vsub);
			x = rect ? rect->left / fmt->hsub : 0;
			y = rect ? rect->top / fmt->vsub : 0;
		}

		pitch[i] = p_pitch;
		addr[i] = cur + (dma_addr_t)y * p_pitch + x * fmt->bpp[i];
		cur += p_size;
	}

	/* Hardware expects V before U for planar YUV420 (I420 -> YV12 order) */
	if (fmt->swap_uv_planes && fmt->planes == 3)
		swap(addr[1], addr[2]);
}

static int sun8i_g2d_check_planes(const struct sun8i_g2d_fmt *fmt,
				  const dma_addr_t addr[3],
				  const u32 pitch[3], bool check_pitch)
{
	unsigned int i;

	for (i = 0; i < fmt->planes; i++) {
		if (!IS_ALIGNED(addr[i], SUN8I_G2D_ADDR_ALIGN))
			return -EINVAL;
		if (check_pitch && !IS_ALIGNED(pitch[i], SUN8I_G2D_PITCH_ALIGN))
			return -EINVAL;
	}

	return 0;
}

static u32 sun8i_g2d_vsu_coef_index(u32 step)
{
	u32 scale = step >> (G2D_VSU_PHASE_FRAC_BITS - 3);
	u32 int_part = scale >> 3;
	u32 float_part = scale & 0x7;

	switch (int_part) {
	case 0:
		return 0;
	case 1:
		return float_part;
	case 2:
		return 8 + (float_part >> 1);
	case 3:
		return 12;
	case 4:
		return 13;
	default:
		return 14;
	}
}

static void sun8i_g2d_calc_coarse(struct sun8i_g2d_ovl_v_reg *v0,
				  const struct sun8i_g2d_fmt *fmt,
				  u32 in_w, u32 in_h, u32 out_w, u32 out_h,
				  u32 *mid_w, u32 *mid_h)
{
	/* Packed YUV422 bypasses the overlay coarse prescaler */
	if (fmt->hw_fmt >= G2D_HW_FMT_YUYV && fmt->hw_fmt <= G2D_HW_FMT_VYUY) {
		*mid_w = in_w;
		*mid_h = in_h;
		return;
	}

	if (in_w >= (out_w << 3))
		*mid_w = min(out_w << 3, SUN8I_G2D_VSU_MAX_WIDTH);
	else
		*mid_w = min(in_w, SUN8I_G2D_VSU_MAX_WIDTH);

	if (*mid_w != in_w) {
		v0->hor_down_sample0 = (*mid_w << 16) | in_w;
		if (fmt->hsub == 2)
			v0->hor_down_sample1 = (*mid_w << 15) | ((in_w + 1) >> 1);
		else
			v0->hor_down_sample1 = v0->hor_down_sample0;
	}

	if (in_h >= (out_h << 2)) {
		*mid_h = out_h << 2;
		v0->ver_down_sample0 = (*mid_h << 16) | in_h;
		if (fmt->vsub == 2)
			v0->ver_down_sample1 = (*mid_h << 15) | ((in_h + 1) >> 1);
		else
			v0->ver_down_sample1 = v0->ver_down_sample0;
	} else {
		*mid_h = in_h;
	}
}

static void sun8i_g2d_program_vsu(struct sun8i_g2d_vsu_reg *vsu,
				  const struct sun8i_g2d_fmt *fmt,
				  u32 in_w, u32 in_h, u32 out_w, u32 out_h)
{
	bool is_planar_yuv = fmt->hw_fmt > G2D_HW_FMT_VYUY;
	u32 yhstep, yvstep, ch_w, ch_h, ch_coef_step;
	u32 yh_idx, yv_idx, ch_idx;

	vsu->vs_ctrl = G2D_VSU_CTRL_EN | G2D_VSU_CTRL_COEF_SEL;
	if (is_planar_yuv)
		vsu->vs_ctrl |= G2D_VSU_CTRL_FILTER_TYPE;

	vsu->out_size = ((out_h - 1) << 16) | (out_w - 1);
	vsu->glb_alpha = 0xff;
	vsu->y_ch_size = ((in_h - 1) << 16) | (in_w - 1);

	yhstep = div64_u64((u64)in_w << G2D_VSU_PHASE_FRAC_BITS, out_w);
	yvstep = div64_u64((u64)in_h << G2D_VSU_PHASE_FRAC_BITS, out_h);
	vsu->y_hor_step = yhstep << G2D_VSU_PHASE_REG_SHIFT;
	vsu->y_ver_step = yvstep << G2D_VSU_PHASE_REG_SHIFT;

	if (fmt->is_yuv) {
		ch_w = DIV_ROUND_UP(in_w, fmt->hsub);
		ch_h = DIV_ROUND_UP(in_h, fmt->vsub);
		vsu->c_ch_size = ((ch_h - 1) << 16) | (ch_w - 1);
		vsu->c_hor_step = (fmt->hsub == 2) ? yhstep :
				  ((yhstep / fmt->hsub) << G2D_VSU_PHASE_REG_SHIFT);
		vsu->c_ver_step = (fmt->vsub == 2) ? yvstep :
				  ((yvstep / fmt->vsub) << G2D_VSU_PHASE_REG_SHIFT);
		ch_coef_step = yhstep / fmt->hsub;
		if (fmt->vsub == 2) {
			vsu->c_hor_phase = G2D_VSU_CHROMA_PHASE_420;
			vsu->c_ver_phase = G2D_VSU_CHROMA_PHASE_420;
		}
	} else {
		vsu->c_ch_size = vsu->y_ch_size;
		vsu->c_hor_step = vsu->y_hor_step;
		vsu->c_ver_step = vsu->y_ver_step;
		ch_coef_step = yhstep;
	}

	yh_idx = sun8i_g2d_vsu_coef_index(yhstep) * G2D_VSU_PHASE_NUM;
	memcpy(vsu->y_hor_filter_coef, &sun8i_g2d_lan2_coeff[yh_idx],
	       sizeof(vsu->y_hor_filter_coef));

	if (is_planar_yuv) {
		yv_idx = sun8i_g2d_vsu_coef_index(yvstep) * G2D_VSU_PHASE_NUM;
		memcpy(vsu->y_ver_filter_coef, &sun8i_g2d_lan2_coeff[yv_idx],
		       sizeof(vsu->y_ver_filter_coef));
	} else {
		memcpy(vsu->y_ver_filter_coef, sun8i_g2d_linear_coeff,
		       sizeof(vsu->y_ver_filter_coef));
	}

	ch_idx = sun8i_g2d_vsu_coef_index(ch_coef_step) * G2D_VSU_PHASE_NUM;
	memcpy(vsu->c_hor_filter_coef, &sun8i_g2d_lan2_coeff[ch_idx],
	       sizeof(vsu->c_hor_filter_coef));
}

static bool sun8i_g2d_is_bt709(const struct v4l2_pix_format *pix)
{
	if (pix->ycbcr_enc == V4L2_YCBCR_ENC_709)
		return true;
	if (pix->ycbcr_enc == V4L2_YCBCR_ENC_601)
		return false;
	return pix->colorspace == V4L2_COLORSPACE_REC709;
}

static bool sun8i_g2d_is_limited(const struct v4l2_pix_format *pix,
				 const struct sun8i_g2d_fmt *fmt)
{
	if (pix->quantization == V4L2_QUANTIZATION_LIM_RANGE)
		return true;
	if (pix->quantization == V4L2_QUANTIZATION_FULL_RANGE)
		return false;
	return fmt->is_yuv;
}

int sun8i_g2d_build_rot_frame(struct sun8i_g2d_rcq_slot *slot,
			      const struct sun8i_g2d_job *job)
{
	struct sun8i_g2d_rcq_head *hd = slot->vaddr;
	u8 *payload = (u8 *)slot->vaddr + G2D_ROT_FRAME_BLOCKS * sizeof(*hd);
	dma_addr_t p_off = slot->paddr + G2D_ROT_FRAME_BLOCKS * sizeof(*hd);
	struct sun8i_g2d_core_reg *core;
	struct sun8i_g2d_rot_reg *rot;
	dma_addr_t src_addr[3], dst_addr[3];
	u32 src_pitch[3], dst_pitch[3];
	u32 rot_ctl, offset = 0;
	int ret;

	sun8i_g2d_calc_planes(job->src_dma, &job->src_pix, job->src_fmt,
			      &job->src_crop, src_addr, src_pitch);
	ret = sun8i_g2d_check_planes(job->src_fmt, src_addr, src_pitch, false);
	if (ret)
		return ret;

	sun8i_g2d_calc_planes(job->dst_dma, &job->dst_pix, job->dst_fmt,
			      &job->dst_compose, dst_addr, dst_pitch);
	ret = sun8i_g2d_check_planes(job->dst_fmt, dst_addr, dst_pitch, true);
	if (ret)
		return ret;

	memset(slot->vaddr, 0, G2D_ROT_FRAME_SIZE);

	core = (struct sun8i_g2d_core_reg *)(payload + offset);
	core->core_ctl = G2D_CORE_CTL_ROTATE_EN;
	sun8i_g2d_rcq_set_head(&hd[0], p_off + offset, sizeof(*core),
			       G2D_CORE_BASE);
	offset += G2D_RCQ_ALIGN(sizeof(*core));

	rot = (struct sun8i_g2d_rot_reg *)(payload + offset);
	rot_ctl = FIELD_PREP(G2D_ROT_CTL_MODE_MASK, G2D_ROT_CTL_MODE_COPY_ROT) |
		  FIELD_PREP(G2D_ROT_CTL_DEGREE_MASK, (job->rotate / 90) & 3);
	if (job->vflip)
		rot_ctl |= G2D_ROT_CTL_VFLIP;
	if (job->hflip)
		rot_ctl |= G2D_ROT_CTL_HFLIP;

	rot->rot_ctrl = rot_ctl;
	rot->in_fmt = job->src_fmt->hw_fmt & 0x3f;
	rot->in_size = ((job->src_crop.height - 1) << 16) |
		       (job->src_crop.width - 1);
	rot->in_pitch0 = src_pitch[0];
	rot->in_pitch1 = src_pitch[1];
	rot->in_pitch2 = src_pitch[2];
	rot->in_laddr0 = lower_32_bits(src_addr[0]);
	rot->in_haddr0 = upper_32_bits(src_addr[0]) & 0xff;
	rot->in_laddr1 = lower_32_bits(src_addr[1]);
	rot->in_haddr1 = upper_32_bits(src_addr[1]) & 0xff;
	rot->in_laddr2 = lower_32_bits(src_addr[2]);
	rot->in_haddr2 = upper_32_bits(src_addr[2]) & 0xff;

	rot->out_size = ((job->dst_compose.height - 1) << 16) |
			(job->dst_compose.width - 1);
	rot->out_pitch0 = dst_pitch[0];
	rot->out_pitch1 = dst_pitch[1];
	rot->out_pitch2 = dst_pitch[2];
	rot->out_laddr0 = lower_32_bits(dst_addr[0]);
	rot->out_haddr0 = upper_32_bits(dst_addr[0]) & 0xff;
	rot->out_laddr1 = lower_32_bits(dst_addr[1]);
	rot->out_haddr1 = upper_32_bits(dst_addr[1]) & 0xff;
	rot->out_laddr2 = lower_32_bits(dst_addr[2]);
	rot->out_haddr2 = upper_32_bits(dst_addr[2]) & 0xff;

	sun8i_g2d_rcq_set_head(&hd[1], p_off + offset, sizeof(*rot),
			       G2D_ROT_BASE);

	slot->header_len = G2D_ROT_FRAME_BLOCKS * sizeof(*hd);
	slot->frame_cnt = 1;
	return 0;
}

int sun8i_g2d_build_mixer_frame(struct sun8i_g2d_rcq_slot *slot,
				const struct sun8i_g2d_job *job)
{
	static const u32 ui_bases[3] = {
		G2D_UI0_BASE, G2D_UI1_BASE, G2D_UI2_BASE
	};
	struct sun8i_g2d_rcq_head *hd = slot->vaddr;
	u8 *payload = (u8 *)slot->vaddr + G2D_MIXER_FRAME_BLOCKS * sizeof(*hd);
	dma_addr_t p_off = slot->paddr + G2D_MIXER_FRAME_BLOCKS * sizeof(*hd);
	struct sun8i_g2d_core_reg *core;
	struct sun8i_g2d_ovl_v_reg *v0;
	struct sun8i_g2d_ovl_u_reg *ui;
	struct sun8i_g2d_vsu_reg *vsu;
	struct sun8i_g2d_bld_reg *bld;
	struct sun8i_g2d_wb_reg *wb;
	dma_addr_t src_addr[3], dst_addr[3];
	u32 src_pitch[3], dst_pitch[3];
	u32 mid_w, mid_h, offset = 0;
	bool full_copy;
	unsigned int i;
	int ret;

	if (!job->src_crop.width || !job->src_crop.height ||
	    !job->dst_compose.width || !job->dst_compose.height)
		return -EINVAL;

	sun8i_g2d_calc_planes(job->src_dma, &job->src_pix, job->src_fmt,
			      &job->src_crop, src_addr, src_pitch);
	ret = sun8i_g2d_check_planes(job->src_fmt, src_addr, src_pitch, false);
	if (ret)
		return ret;

	sun8i_g2d_calc_planes(job->dst_dma, &job->dst_pix, job->dst_fmt,
			      NULL, dst_addr, dst_pitch);
	ret = sun8i_g2d_check_planes(job->dst_fmt, dst_addr, dst_pitch, true);
	if (ret)
		return ret;

	memset(slot->vaddr, 0, G2D_MIXER_FRAME_SIZE);

	/* Block 0: G2D_CORE */
	core = (struct sun8i_g2d_core_reg *)(payload + offset);
	core->core_ctl = G2D_CORE_CTL_MIXER_EN;
	sun8i_g2d_rcq_set_head(&hd[0], p_off + offset, sizeof(*core),
			       G2D_CORE_BASE);
	offset += G2D_RCQ_ALIGN(sizeof(*core));

	/* Block 1: G2D_V0 */
	v0 = (struct sun8i_g2d_ovl_v_reg *)(payload + offset);
	v0->ovl_attr = G2D_OVL_ATTR_EN |
		       FIELD_PREP(G2D_OVL_ATTR_FMT_MASK, job->src_fmt->hw_fmt) |
		       FIELD_PREP(G2D_OVL_ATTR_GLBALPHA_MASK, 0xff);
	v0->ovl_mem = ((job->src_crop.height - 1) << 16) |
		      (job->src_crop.width - 1);
	v0->ovl_winsize = v0->ovl_mem;
	v0->ovl_mem_pitch0 = src_pitch[0];
	v0->ovl_mem_pitch1 = src_pitch[1];
	v0->ovl_mem_pitch2 = src_pitch[2];
	v0->ovl_mem_low_addr0 = lower_32_bits(src_addr[0]);
	v0->ovl_mem_low_addr1 = lower_32_bits(src_addr[1]);
	v0->ovl_mem_low_addr2 = lower_32_bits(src_addr[2]);
	v0->ovl_mem_high_addr = (upper_32_bits(src_addr[0]) & 0xff) |
				((upper_32_bits(src_addr[1]) & 0xff) << 8) |
				((upper_32_bits(src_addr[2]) & 0xff) << 16);
	sun8i_g2d_calc_coarse(v0, job->src_fmt,
			      job->src_crop.width, job->src_crop.height,
			      job->dst_compose.width, job->dst_compose.height,
			      &mid_w, &mid_h);
	if (mid_w > SUN8I_G2D_VSU_MAX_WIDTH ||
	    (u64)mid_w >= (u64)job->dst_compose.width * 16 ||
	    (u64)mid_h >= (u64)job->dst_compose.height * 16)
		return -EINVAL;
	sun8i_g2d_rcq_set_head(&hd[1], p_off + offset, sizeof(*v0), G2D_V0_BASE);
	offset += G2D_RCQ_ALIGN(sizeof(*v0));

	/* Blocks 2..4: G2D_UI0..2 (disabled / zeroed) */
	for (i = 0; i < 3; i++) {
		ui = (struct sun8i_g2d_ovl_u_reg *)(payload + offset);
		sun8i_g2d_rcq_set_head(&hd[2 + i], p_off + offset, sizeof(*ui),
				       ui_bases[i]);
		offset += G2D_RCQ_ALIGN(sizeof(*ui));
	}

	/* Block 5: G2D_VSU */
	vsu = (struct sun8i_g2d_vsu_reg *)(payload + offset);
	if (job->src_fmt->is_yuv || mid_w != job->dst_compose.width ||
	    mid_h != job->dst_compose.height)
		sun8i_g2d_program_vsu(vsu, job->src_fmt, mid_w, mid_h,
				      job->dst_compose.width,
				      job->dst_compose.height);
	sun8i_g2d_rcq_set_head(&hd[5], p_off + offset, sizeof(*vsu),
			       G2D_VSU_BASE);
	offset += G2D_RCQ_ALIGN(sizeof(*vsu));

	/* Block 6: G2D_BLD */
	bld = (struct sun8i_g2d_bld_reg *)(payload + offset);
	bld->bld_en_ctrl = G2D_BLD_EN_P0_EN;
	bld->bld_fill_color[0] = G2D_BLD_FILL_COLOR_YUV_BLACK;
	bld->bld_fill_color[1] = G2D_BLD_FILL_COLOR_YUV_BLACK;
	bld->mem_size[0] = ((job->dst_compose.height - 1) << 16) |
			   (job->dst_compose.width - 1);
	bld->mem_coor[0] = (job->dst_compose.top << 16) | job->dst_compose.left;
	bld->bld_background_color = job->bg_color;
	if (job->src_fmt->is_yuv && job->bg_color == 0xff000000U) {
		if (sun8i_g2d_is_limited(&job->src_pix, job->src_fmt))
			bld->bld_background_color = 0xff108080U;
		else
			bld->bld_background_color = 0xff008080U;
	}
	bld->out_size = ((job->dst_pix.height - 1) << 16) |
			(job->dst_pix.width - 1);
	full_copy = !job->dst_compose.left && !job->dst_compose.top &&
		    job->dst_compose.width == job->dst_pix.width &&
		    job->dst_compose.height == job->dst_pix.height;
	bld->bld_ctrl = full_copy ? G2D_BLD_CTRL_COPY : G2D_BLD_CTRL_SRCOVER;
	bld->out_color = job->src_fmt->is_yuv ? G2D_BLD_OUT_ALPHA_YUV : 0;
	bld->rop_ctrl = G2D_BLD_ROP_BYPASS_ALL;
	bld->ch3_index0 = G2D_BLD_ROP_CH3_IDX0_DEF;

	if (job->src_fmt->is_yuv != job->dst_fmt->is_yuv) {
		const struct v4l2_pix_format *yuv_pix =
			job->src_fmt->is_yuv ? &job->src_pix : &job->dst_pix;
		int is_709 = sun8i_g2d_is_bt709(yuv_pix) ? 1 : 0;
		int src_lim = sun8i_g2d_is_limited(&job->src_pix,
						   job->src_fmt) ? 1 : 0;
		int dst_lim = sun8i_g2d_is_limited(&job->dst_pix,
						   job->dst_fmt) ? 1 : 0;
		const u32 *coef;

		if (job->src_fmt->is_yuv)
			coef = sun8i_g2d_csc_yuv2rgb[is_709][src_lim][dst_lim];
		else
			coef = sun8i_g2d_csc_rgb2yuv[is_709][src_lim][dst_lim];

		bld->cs_ctrl = G2D_BLD_CS_CTRL_CSC2_EN;
		memcpy(bld->csc2, coef, sizeof(bld->csc2));
	}
	sun8i_g2d_rcq_set_head(&hd[6], p_off + offset, sizeof(*bld),
			       G2D_BLD_BASE);
	offset += G2D_RCQ_ALIGN(sizeof(*bld));

	/* Block 7: G2D_WB (fixes vendor haddr2 bug using dst_addr[2]) */
	wb = (struct sun8i_g2d_wb_reg *)(payload + offset);
	wb->wb_attr = job->dst_fmt->hw_fmt & 0x3f;
	wb->data_size = ((job->dst_pix.height - 1) << 16) |
			(job->dst_pix.width - 1);
	wb->pitch0 = dst_pitch[0];
	wb->pitch1 = dst_pitch[1];
	wb->pitch2 = dst_pitch[2];
	wb->laddr0 = lower_32_bits(dst_addr[0]);
	wb->haddr0 = upper_32_bits(dst_addr[0]) & 0xff;
	wb->laddr1 = lower_32_bits(dst_addr[1]);
	wb->haddr1 = upper_32_bits(dst_addr[1]) & 0xff;
	wb->laddr2 = lower_32_bits(dst_addr[2]);
	wb->haddr2 = upper_32_bits(dst_addr[2]) & 0xff;
	sun8i_g2d_rcq_set_head(&hd[7], p_off + offset, sizeof(*wb), G2D_WB_BASE);

	slot->header_len = G2D_MIXER_FRAME_BLOCKS * sizeof(*hd);
	slot->frame_cnt = 1;
	return 0;
}
