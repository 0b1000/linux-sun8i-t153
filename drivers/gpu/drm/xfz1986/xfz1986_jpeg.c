// SPDX-License-Identifier: GPL-2.0-only
/*
 * Clean-room pure-integer Baseline SOF0 4:2:0 JPEG encoder for XFZ1986 USB
 * display devices (compatible with tjpgd / esp_new_jpeg decoders).
 */

#include <linux/bitops.h>
#include <linux/errno.h>
#include <linux/minmax.h>
#include <linux/types.h>

#include "xfz1986.h"

#define JPEG_MAX_DIM		4096U
#define JPEG_MIN_ADAPT_QUALITY	10U
#define JPEG_ADAPT_STEP		10U

/* Loeffler 1989 1D DCT fixed-point constants scaled by 2^CONST_BITS. */
#define DCT_CONST_BITS		13
#define DCT_PASS1_BITS		2

#define DCT_F_0_298		2446	/* 0.298631336 * 8192 */
#define DCT_F_0_390		3196	/* 0.390180644 * 8192 */
#define DCT_F_0_541		4433	/* 0.541196100 * 8192 */
#define DCT_F_0_765		6270	/* 0.765366865 * 8192 */
#define DCT_F_0_899		7373	/* 0.899976223 * 8192 */
#define DCT_F_1_175		9633	/* 1.175875602 * 8192 */
#define DCT_F_1_501		12299	/* 1.501321110 * 8192 */
#define DCT_F_1_847		15137	/* 1.847759065 * 8192 */
#define DCT_F_1_961		16069	/* 1.961570560 * 8192 */
#define DCT_F_2_053		16819	/* 2.053119869 * 8192 */
#define DCT_F_2_562		20995	/* 2.562915447 * 8192 */
#define DCT_F_3_072		25172	/* 3.072711026 * 8192 */

/* ITU-T T.81 Annex A.3.6 zigzag scan order (zigzag idx -> natural idx). */
static const u8 jpeg_zigzag[64] = {
	 0,  1,  8, 16,  9,  2,  3, 10,
	17, 24, 32, 25, 18, 11,  4,  5,
	12, 19, 26, 33, 40, 48, 41, 34,
	27, 20, 13,  6,  7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36,
	29, 22, 15, 23, 30, 37, 44, 51,
	58, 59, 52, 45, 38, 31, 39, 46,
	53, 60, 61, 54, 47, 55, 62, 63,
};

/* ITU-T T.81 Annex K.1 standard luminance quantization table. */
static const u8 std_luma_qt[64] = {
	16,  11,  10,  16,  24,  40,  51,  61,
	12,  12,  14,  19,  26,  58,  60,  55,
	14,  13,  16,  24,  40,  57,  69,  56,
	14,  17,  22,  29,  51,  87,  80,  62,
	18,  22,  37,  56,  68, 109, 103,  77,
	24,  35,  55,  64,  81, 104, 113,  92,
	49,  64,  78,  87, 103, 121, 120, 101,
	72,  92,  95,  98, 112, 100, 103,  99,
};

/* ITU-T T.81 Annex K.1 standard chrominance quantization table. */
static const u8 std_chroma_qt[64] = {
	17,  18,  24,  47,  99,  99,  99,  99,
	18,  21,  26,  66,  99,  99,  99,  99,
	24,  26,  56,  99,  99,  99,  99,  99,
	47,  66,  99,  99,  99,  99,  99,  99,
	99,  99,  99,  99,  99,  99,  99,  99,
	99,  99,  99,  99,  99,  99,  99,  99,
	99,  99,  99,  99,  99,  99,  99,  99,
	99,  99,  99,  99,  99,  99,  99,  99,
};

/* ITU-T T.81 Annex K.3 standard Huffman tables. */
static const u8 dc_luma_bits[16] = {
	0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0,
};

static const u8 dc_luma_vals[12] = {
	0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11,
};

static const u8 dc_chroma_bits[16] = {
	0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0,
};

static const u8 dc_chroma_vals[12] = {
	0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11,
};

static const u8 ac_luma_bits[16] = {
	0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d,
};

static const u8 ac_luma_vals[162] = {
	0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12,
	0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07,
	0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08,
	0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0,
	0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16,
	0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28,
	0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39,
	0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
	0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
	0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
	0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79,
	0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
	0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98,
	0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
	0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6,
	0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5,
	0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4,
	0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
	0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea,
	0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
	0xf9, 0xfa,
};

static const u8 ac_chroma_bits[16] = {
	0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77,
};

static const u8 ac_chroma_vals[162] = {
	0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21,
	0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71,
	0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91,
	0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0,
	0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34,
	0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26,
	0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38,
	0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
	0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58,
	0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68,
	0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78,
	0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
	0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96,
	0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5,
	0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4,
	0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
	0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2,
	0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
	0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9,
	0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
	0xf9, 0xfa,
};

/* Precomputed Annex K.3 encode LUTs (zero stack and zero mutable state). */
static const u16 dc_luma_code[12] = {
	0x0000, 0x0002, 0x0003, 0x0004, 0x0005, 0x0006, 0x000e, 0x001e,
	0x003e, 0x007e, 0x00fe, 0x01fe,
};

static const u8 dc_luma_len[12] = {
	 2,  3,  3,  3,  3,  3,  4,  5,  6,  7,  8,  9,
};

static const u16 dc_chroma_code[12] = {
	0x0000, 0x0001, 0x0002, 0x0006, 0x000e, 0x001e, 0x003e, 0x007e,
	0x00fe, 0x01fe, 0x03fe, 0x07fe,
};

static const u8 dc_chroma_len[12] = {
	 2,  2,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11,
};

static const u16 ac_luma_code[256] = {
	0x000a, 0x0000, 0x0001, 0x0004, 0x000b, 0x001a, 0x0078, 0x00f8,
	0x03f6, 0xff82, 0xff83, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x000c, 0x001b, 0x0079, 0x01f6, 0x07f6, 0xff84, 0xff85,
	0xff86, 0xff87, 0xff88, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x001c, 0x00f9, 0x03f7, 0x0ff4, 0xff89, 0xff8a, 0xff8b,
	0xff8c, 0xff8d, 0xff8e, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x003a, 0x01f7, 0x0ff5, 0xff8f, 0xff90, 0xff91, 0xff92,
	0xff93, 0xff94, 0xff95, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x003b, 0x03f8, 0xff96, 0xff97, 0xff98, 0xff99, 0xff9a,
	0xff9b, 0xff9c, 0xff9d, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x007a, 0x07f7, 0xff9e, 0xff9f, 0xffa0, 0xffa1, 0xffa2,
	0xffa3, 0xffa4, 0xffa5, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x007b, 0x0ff6, 0xffa6, 0xffa7, 0xffa8, 0xffa9, 0xffaa,
	0xffab, 0xffac, 0xffad, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x00fa, 0x0ff7, 0xffae, 0xffaf, 0xffb0, 0xffb1, 0xffb2,
	0xffb3, 0xffb4, 0xffb5, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x01f8, 0x7fc0, 0xffb6, 0xffb7, 0xffb8, 0xffb9, 0xffba,
	0xffbb, 0xffbc, 0xffbd, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x01f9, 0xffbe, 0xffbf, 0xffc0, 0xffc1, 0xffc2, 0xffc3,
	0xffc4, 0xffc5, 0xffc6, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x01fa, 0xffc7, 0xffc8, 0xffc9, 0xffca, 0xffcb, 0xffcc,
	0xffcd, 0xffce, 0xffcf, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x03f9, 0xffd0, 0xffd1, 0xffd2, 0xffd3, 0xffd4, 0xffd5,
	0xffd6, 0xffd7, 0xffd8, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x03fa, 0xffd9, 0xffda, 0xffdb, 0xffdc, 0xffdd, 0xffde,
	0xffdf, 0xffe0, 0xffe1, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x07f8, 0xffe2, 0xffe3, 0xffe4, 0xffe5, 0xffe6, 0xffe7,
	0xffe8, 0xffe9, 0xffea, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0xffeb, 0xffec, 0xffed, 0xffee, 0xffef, 0xfff0, 0xfff1,
	0xfff2, 0xfff3, 0xfff4, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x07f9, 0xfff5, 0xfff6, 0xfff7, 0xfff8, 0xfff9, 0xfffa, 0xfffb,
	0xfffc, 0xfffd, 0xfffe, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
};

static const u8 ac_luma_len[256] = {
	 4,  2,  2,  3,  4,  5,  7,  8, 10, 16, 16,  0,
	 0,  0,  0,  0,  0,  4,  5,  7,  9, 11, 16, 16,
	16, 16, 16,  0,  0,  0,  0,  0,  0,  5,  8, 10,
	12, 16, 16, 16, 16, 16, 16,  0,  0,  0,  0,  0,
	 0,  6,  9, 12, 16, 16, 16, 16, 16, 16, 16,  0,
	 0,  0,  0,  0,  0,  6, 10, 16, 16, 16, 16, 16,
	16, 16, 16,  0,  0,  0,  0,  0,  0,  7, 11, 16,
	16, 16, 16, 16, 16, 16, 16,  0,  0,  0,  0,  0,
	 0,  7, 12, 16, 16, 16, 16, 16, 16, 16, 16,  0,
	 0,  0,  0,  0,  0,  8, 12, 16, 16, 16, 16, 16,
	16, 16, 16,  0,  0,  0,  0,  0,  0,  9, 15, 16,
	16, 16, 16, 16, 16, 16, 16,  0,  0,  0,  0,  0,
	 0,  9, 16, 16, 16, 16, 16, 16, 16, 16, 16,  0,
	 0,  0,  0,  0,  0,  9, 16, 16, 16, 16, 16, 16,
	16, 16, 16,  0,  0,  0,  0,  0,  0, 10, 16, 16,
	16, 16, 16, 16, 16, 16, 16,  0,  0,  0,  0,  0,
	 0, 10, 16, 16, 16, 16, 16, 16, 16, 16, 16,  0,
	 0,  0,  0,  0,  0, 11, 16, 16, 16, 16, 16, 16,
	16, 16, 16,  0,  0,  0,  0,  0,  0, 16, 16, 16,
	16, 16, 16, 16, 16, 16, 16,  0,  0,  0,  0,  0,
	11, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,  0,
	 0,  0,  0,  0,
};

static const u16 ac_chroma_code[256] = {
	0x0000, 0x0001, 0x0004, 0x000a, 0x0018, 0x0019, 0x0038, 0x0078,
	0x01f4, 0x03f6, 0x0ff4, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x000b, 0x0039, 0x00f6, 0x01f5, 0x07f6, 0x0ff5, 0xff88,
	0xff89, 0xff8a, 0xff8b, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x001a, 0x00f7, 0x03f7, 0x0ff6, 0x7fc2, 0xff8c, 0xff8d,
	0xff8e, 0xff8f, 0xff90, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x001b, 0x00f8, 0x03f8, 0x0ff7, 0xff91, 0xff92, 0xff93,
	0xff94, 0xff95, 0xff96, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x003a, 0x01f6, 0xff97, 0xff98, 0xff99, 0xff9a, 0xff9b,
	0xff9c, 0xff9d, 0xff9e, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x003b, 0x03f9, 0xff9f, 0xffa0, 0xffa1, 0xffa2, 0xffa3,
	0xffa4, 0xffa5, 0xffa6, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x0079, 0x07f7, 0xffa7, 0xffa8, 0xffa9, 0xffaa, 0xffab,
	0xffac, 0xffad, 0xffae, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x007a, 0x07f8, 0xffaf, 0xffb0, 0xffb1, 0xffb2, 0xffb3,
	0xffb4, 0xffb5, 0xffb6, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x00f9, 0xffb7, 0xffb8, 0xffb9, 0xffba, 0xffbb, 0xffbc,
	0xffbd, 0xffbe, 0xffbf, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x01f7, 0xffc0, 0xffc1, 0xffc2, 0xffc3, 0xffc4, 0xffc5,
	0xffc6, 0xffc7, 0xffc8, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x01f8, 0xffc9, 0xffca, 0xffcb, 0xffcc, 0xffcd, 0xffce,
	0xffcf, 0xffd0, 0xffd1, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x01f9, 0xffd2, 0xffd3, 0xffd4, 0xffd5, 0xffd6, 0xffd7,
	0xffd8, 0xffd9, 0xffda, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x01fa, 0xffdb, 0xffdc, 0xffdd, 0xffde, 0xffdf, 0xffe0,
	0xffe1, 0xffe2, 0xffe3, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x07f9, 0xffe4, 0xffe5, 0xffe6, 0xffe7, 0xffe8, 0xffe9,
	0xffea, 0xffeb, 0xffec, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x0000, 0x3fe0, 0xffed, 0xffee, 0xffef, 0xfff0, 0xfff1, 0xfff2,
	0xfff3, 0xfff4, 0xfff5, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
	0x03fa, 0x7fc3, 0xfff6, 0xfff7, 0xfff8, 0xfff9, 0xfffa, 0xfffb,
	0xfffc, 0xfffd, 0xfffe, 0x0000, 0x0000, 0x0000, 0x0000, 0x0000,
};

static const u8 ac_chroma_len[256] = {
	 2,  2,  3,  4,  5,  5,  6,  7,  9, 10, 12,  0,
	 0,  0,  0,  0,  0,  4,  6,  8,  9, 11, 12, 16,
	16, 16, 16,  0,  0,  0,  0,  0,  0,  5,  8, 10,
	12, 15, 16, 16, 16, 16, 16,  0,  0,  0,  0,  0,
	 0,  5,  8, 10, 12, 16, 16, 16, 16, 16, 16,  0,
	 0,  0,  0,  0,  0,  6,  9, 16, 16, 16, 16, 16,
	16, 16, 16,  0,  0,  0,  0,  0,  0,  6, 10, 16,
	16, 16, 16, 16, 16, 16, 16,  0,  0,  0,  0,  0,
	 0,  7, 11, 16, 16, 16, 16, 16, 16, 16, 16,  0,
	 0,  0,  0,  0,  0,  7, 11, 16, 16, 16, 16, 16,
	16, 16, 16,  0,  0,  0,  0,  0,  0,  8, 16, 16,
	16, 16, 16, 16, 16, 16, 16,  0,  0,  0,  0,  0,
	 0,  9, 16, 16, 16, 16, 16, 16, 16, 16, 16,  0,
	 0,  0,  0,  0,  0,  9, 16, 16, 16, 16, 16, 16,
	16, 16, 16,  0,  0,  0,  0,  0,  0,  9, 16, 16,
	16, 16, 16, 16, 16, 16, 16,  0,  0,  0,  0,  0,
	 0,  9, 16, 16, 16, 16, 16, 16, 16, 16, 16,  0,
	 0,  0,  0,  0,  0, 11, 16, 16, 16, 16, 16, 16,
	16, 16, 16,  0,  0,  0,  0,  0,  0, 14, 16, 16,
	16, 16, 16, 16, 16, 16, 16,  0,  0,  0,  0,  0,
	10, 15, 16, 16, 16, 16, 16, 16, 16, 16, 16,  0,
	 0,  0,  0,  0,
};

struct xfz1986_bit_writer {
	u8 *dst;
	size_t cap;
	size_t pos;
	u32 bit_buf;
	int bit_cnt;
	bool overflow;
};

static inline void bw_put_raw_u8(struct xfz1986_bit_writer *bw, u8 val)
{
	if (bw->pos >= bw->cap) {
		bw->overflow = true;
		return;
	}
	bw->dst[bw->pos++] = val;
}

static inline void bw_put_raw_be16(struct xfz1986_bit_writer *bw, u16 val)
{
	bw_put_raw_u8(bw, val >> 8);
	bw_put_raw_u8(bw, val & 0xff);
}

static inline void bw_put_raw_buf(struct xfz1986_bit_writer *bw,
				  const u8 *buf, size_t len)
{
	size_t i;

	if (len > bw->cap || bw->pos > bw->cap - len) {
		bw->overflow = true;
		return;
	}
	for (i = 0; i < len; i++)
		bw->dst[bw->pos++] = buf[i];
}

static inline void bw_put_bits(struct xfz1986_bit_writer *bw, u32 val,
			       int nbits)
{
	bw->bit_buf = (bw->bit_buf << nbits) | (val & ((1U << nbits) - 1U));
	bw->bit_cnt += nbits;

	while (bw->bit_cnt >= 8) {
		u8 byte = (bw->bit_buf >> (bw->bit_cnt - 8)) & 0xff;

		bw->bit_cnt -= 8;
		if (bw->pos >= bw->cap) {
			bw->overflow = true;
			return;
		}
		bw->dst[bw->pos++] = byte;
		if (byte == 0xff) {
			if (bw->pos >= bw->cap) {
				bw->overflow = true;
				return;
			}
			bw->dst[bw->pos++] = 0x00;
		}
	}
}

static inline void bw_flush_ones(struct xfz1986_bit_writer *bw)
{
	if (bw->bit_cnt > 0) {
		int pad = 8 - bw->bit_cnt;

		bw_put_bits(bw, (1U << pad) - 1U, pad);
	}
}

static void jpeg_build_qtable(u8 dst_zz[64], const u8 base[64],
			      unsigned int quality)
{
	unsigned int scale = quality < 50 ? 5000 / quality : 200 - 2 * quality;
	unsigned int i;

	for (i = 0; i < 64; i++) {
		unsigned int val = (base[jpeg_zigzag[i]] * scale + 50) / 100;

		dst_zz[i] = (u8)clamp(val, 1U, 255U);
	}
}

static void jpeg_emit_dqt(struct xfz1986_bit_writer *bw, u8 id,
			  const u8 qtable_zz[64])
{
	bw_put_raw_be16(bw, 0xffdb);
	bw_put_raw_be16(bw, 67);
	bw_put_raw_u8(bw, id);
	bw_put_raw_buf(bw, qtable_zz, 64);
}

static void jpeg_emit_dht(struct xfz1986_bit_writer *bw, u8 tc_th,
			  const u8 bits[16], const u8 *vals, size_t nvals)
{
	bw_put_raw_be16(bw, 0xffc4);
	bw_put_raw_be16(bw, (u16)(2 + 1 + 16 + nvals));
	bw_put_raw_u8(bw, tc_th);
	bw_put_raw_buf(bw, bits, 16);
	bw_put_raw_buf(bw, vals, nvals);
}

static void jpeg_emit_headers(struct xfz1986_bit_writer *bw,
			      unsigned int width, unsigned int height,
			      const u8 qtable_zz[2][64])
{
	static const u8 app0_jfif[] = {
		0xff, 0xe0, 0x00, 0x10, 'J', 'F', 'I', 'F',
		0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01,
		0x00, 0x00,
	};
	static const u8 sof0_tail[] = {
		0x03,
		0x01, 0x22, 0x00,	/* Y:  id=1, 2x2, QT0 */
		0x02, 0x11, 0x01,	/* Cb: id=2, 1x1, QT1 */
		0x03, 0x11, 0x01,	/* Cr: id=3, 1x1, QT1 */
	};
	static const u8 sos[] = {
		0xff, 0xda, 0x00, 0x0c, 0x03,
		0x01, 0x00,		/* Y:  DC0 / AC0 */
		0x02, 0x11,		/* Cb: DC1 / AC1 */
		0x03, 0x11,		/* Cr: DC1 / AC1 */
		0x00, 0x3f, 0x00,	/* Ss=0, Se=63, Ah=0, Al=0 */
	};

	bw_put_raw_be16(bw, 0xffd8);
	bw_put_raw_buf(bw, app0_jfif, sizeof(app0_jfif));

	jpeg_emit_dqt(bw, 0x00, qtable_zz[0]);
	jpeg_emit_dqt(bw, 0x01, qtable_zz[1]);

	/* Baseline SOF0 (8-bit, 3 components, 4:2:0). */
	bw_put_raw_be16(bw, 0xffc0);
	bw_put_raw_be16(bw, 17);
	bw_put_raw_u8(bw, 8);
	bw_put_raw_be16(bw, (u16)height);
	bw_put_raw_be16(bw, (u16)width);
	bw_put_raw_buf(bw, sof0_tail, sizeof(sof0_tail));

	jpeg_emit_dht(bw, 0x00, dc_luma_bits, dc_luma_vals,
		      sizeof(dc_luma_vals));
	jpeg_emit_dht(bw, 0x10, ac_luma_bits, ac_luma_vals,
		      sizeof(ac_luma_vals));
	jpeg_emit_dht(bw, 0x01, dc_chroma_bits, dc_chroma_vals,
		      sizeof(dc_chroma_vals));
	jpeg_emit_dht(bw, 0x11, ac_chroma_bits, ac_chroma_vals,
		      sizeof(ac_chroma_vals));

	bw_put_raw_buf(bw, sos, sizeof(sos));
}

static inline s32 dct_descale(s32 x, int n)
{
	return (x + (1 << (n - 1))) >> n;
}

/*
 * Pure-integer 2D 8x8 forward DCT (Loeffler 1989).
 * Input:  level-shifted samples in [-128, 127].
 * Output: 8 * F(u, v) in natural row-major order.
 */
static void jpeg_fdct_8x8(s32 block[64])
{
	int i;

	/* Pass 1: rows */
	for (i = 0; i < 8; i++) {
		s32 *row = &block[i * 8];
		s32 t0 = row[0] + row[7];
		s32 t7 = row[0] - row[7];
		s32 t1 = row[1] + row[6];
		s32 t6 = row[1] - row[6];
		s32 t2 = row[2] + row[5];
		s32 t5 = row[2] - row[5];
		s32 t3 = row[3] + row[4];
		s32 t4 = row[3] - row[4];
		s32 t10 = t0 + t3;
		s32 t13 = t0 - t3;
		s32 t11 = t1 + t2;
		s32 t12 = t1 - t2;
		s32 z1, z2, z3, z4, z5;

		row[0] = (t10 + t11) << DCT_PASS1_BITS;
		row[4] = (t10 - t11) << DCT_PASS1_BITS;

		z1 = (t12 + t13) * DCT_F_0_541;
		row[2] = dct_descale(z1 + t13 * DCT_F_0_765,
				     DCT_CONST_BITS - DCT_PASS1_BITS);
		row[6] = dct_descale(z1 - t12 * DCT_F_1_847,
				     DCT_CONST_BITS - DCT_PASS1_BITS);

		z1 = t4 + t7;
		z2 = t5 + t6;
		z3 = t4 + t6;
		z4 = t5 + t7;
		z5 = (z3 + z4) * DCT_F_1_175;

		t4 *= DCT_F_0_298;
		t5 *= DCT_F_2_053;
		t6 *= DCT_F_3_072;
		t7 *= DCT_F_1_501;
		z1 *= -DCT_F_0_899;
		z2 *= -DCT_F_2_562;
		z3 *= -DCT_F_1_961;
		z4 *= -DCT_F_0_390;
		z3 += z5;
		z4 += z5;

		row[7] = dct_descale(t4 + z1 + z3,
				     DCT_CONST_BITS - DCT_PASS1_BITS);
		row[5] = dct_descale(t5 + z2 + z4,
				     DCT_CONST_BITS - DCT_PASS1_BITS);
		row[3] = dct_descale(t6 + z2 + z3,
				     DCT_CONST_BITS - DCT_PASS1_BITS);
		row[1] = dct_descale(t7 + z1 + z4,
				     DCT_CONST_BITS - DCT_PASS1_BITS);
	}

	/* Pass 2: columns */
	for (i = 0; i < 8; i++) {
		s32 *col = &block[i];
		s32 t0 = col[0] + col[56];
		s32 t7 = col[0] - col[56];
		s32 t1 = col[8] + col[48];
		s32 t6 = col[8] - col[48];
		s32 t2 = col[16] + col[40];
		s32 t5 = col[16] - col[40];
		s32 t3 = col[24] + col[32];
		s32 t4 = col[24] - col[32];
		s32 t10 = t0 + t3;
		s32 t13 = t0 - t3;
		s32 t11 = t1 + t2;
		s32 t12 = t1 - t2;
		s32 z1, z2, z3, z4, z5;

		col[0] = dct_descale(t10 + t11, DCT_PASS1_BITS);
		col[32] = dct_descale(t10 - t11, DCT_PASS1_BITS);

		z1 = (t12 + t13) * DCT_F_0_541;
		col[16] = dct_descale(z1 + t13 * DCT_F_0_765,
				      DCT_CONST_BITS + DCT_PASS1_BITS);
		col[48] = dct_descale(z1 - t12 * DCT_F_1_847,
				      DCT_CONST_BITS + DCT_PASS1_BITS);

		z1 = t4 + t7;
		z2 = t5 + t6;
		z3 = t4 + t6;
		z4 = t5 + t7;
		z5 = (z3 + z4) * DCT_F_1_175;

		t4 *= DCT_F_0_298;
		t5 *= DCT_F_2_053;
		t6 *= DCT_F_3_072;
		t7 *= DCT_F_1_501;
		z1 *= -DCT_F_0_899;
		z2 *= -DCT_F_2_562;
		z3 *= -DCT_F_1_961;
		z4 *= -DCT_F_0_390;
		z3 += z5;
		z4 += z5;

		col[56] = dct_descale(t4 + z1 + z3,
				      DCT_CONST_BITS + DCT_PASS1_BITS);
		col[40] = dct_descale(t5 + z2 + z4,
				      DCT_CONST_BITS + DCT_PASS1_BITS);
		col[24] = dct_descale(t6 + z2 + z3,
				      DCT_CONST_BITS + DCT_PASS1_BITS);
		col[8] = dct_descale(t7 + z1 + z4,
				     DCT_CONST_BITS + DCT_PASS1_BITS);
	}
}

static inline s16 jpeg_quantize_coeff(s32 val_x8, u8 q)
{
	s32 denom = (s32)q << 3;

	if (val_x8 >= 0)
		return (s16)((val_x8 + (denom >> 1)) / denom);
	return (s16)(-(((-val_x8) + (denom >> 1)) / denom));
}

static inline u8 jpeg_bit_size(s32 val)
{
	u32 mag = val < 0 ? (u32)(-val) : (u32)val;

	return mag ? (u8)fls(mag) : 0;
}

static inline void jpeg_put_vli(struct xfz1986_bit_writer *bw, s32 val,
				u8 nbits)
{
	u32 bits = val < 0 ? (u32)(val + (1 << nbits) - 1) : (u32)val;

	bw_put_bits(bw, bits, nbits);
}

static void jpeg_encode_block(struct xfz1986_bit_writer *bw, s32 block[64],
			      const u8 qtable_zz[64], s16 *prev_dc,
			      bool is_chroma)
{
	const u16 *dc_code = is_chroma ? dc_chroma_code : dc_luma_code;
	const u8 *dc_len = is_chroma ? dc_chroma_len : dc_luma_len;
	const u16 *ac_code = is_chroma ? ac_chroma_code : ac_luma_code;
	const u8 *ac_len = is_chroma ? ac_chroma_len : ac_luma_len;
	unsigned int zero_run = 0;
	unsigned int i;
	s16 dc, diff;
	u8 nbits;

	jpeg_fdct_8x8(block);

	dc = jpeg_quantize_coeff(block[0], qtable_zz[0]);
	dc = clamp(dc, (s16)-1024, (s16)1016);
	diff = dc - *prev_dc;
	*prev_dc = dc;

	nbits = jpeg_bit_size(diff);
	bw_put_bits(bw, dc_code[nbits], dc_len[nbits]);
	if (nbits)
		jpeg_put_vli(bw, diff, nbits);

	for (i = 1; i < 64; i++) {
		s16 ac = jpeg_quantize_coeff(block[jpeg_zigzag[i]],
					     qtable_zz[i]);
		u8 sym;

		ac = clamp(ac, (s16)-1023, (s16)1023);
		if (!ac) {
			zero_run++;
			continue;
		}
		while (zero_run >= 16) {
			bw_put_bits(bw, ac_code[0xf0], ac_len[0xf0]);
			zero_run -= 16;
		}
		nbits = jpeg_bit_size(ac);
		sym = (u8)((zero_run << 4) | nbits);
		bw_put_bits(bw, ac_code[sym], ac_len[sym]);
		jpeg_put_vli(bw, ac, nbits);
		zero_run = 0;
	}

	if (zero_run)
		bw_put_bits(bw, ac_code[0x00], ac_len[0x00]);
}

static void jpeg_load_luma_block(s32 block[64], const u8 *src,
				 unsigned int src_pitch,
				 unsigned int width, unsigned int height,
				 unsigned int x0, unsigned int y0)
{
	unsigned int dy, dx;

	for (dy = 0; dy < 8; dy++) {
		unsigned int sy = min(y0 + dy, height - 1);
		const u8 *row = src + (size_t)sy * src_pitch;

		for (dx = 0; dx < 8; dx++) {
			unsigned int sx = min(x0 + dx, width - 1);
			const u8 *px = row + (size_t)sx * 4;
			s32 b = px[0];
			s32 g = px[1];
			s32 r = px[2];

			block[dy * 8 + dx] = ((77 * r + 150 * g + 29 * b) >> 8)
					     - 128;
		}
	}
}

static void jpeg_load_chroma_block(s32 block[64], const u8 *src,
				   unsigned int src_pitch,
				   unsigned int width, unsigned int height,
				   unsigned int x0, unsigned int y0, bool is_cr)
{
	unsigned int dy, dx;

	for (dy = 0; dy < 8; dy++) {
		unsigned int sy0 = min(y0 + dy * 2, height - 1);
		unsigned int sy1 = min(y0 + dy * 2 + 1, height - 1);
		const u8 *row0 = src + (size_t)sy0 * src_pitch;
		const u8 *row1 = src + (size_t)sy1 * src_pitch;

		for (dx = 0; dx < 8; dx++) {
			unsigned int sx0 = min(x0 + dx * 2, width - 1);
			unsigned int sx1 = min(x0 + dx * 2 + 1, width - 1);
			const u8 *p00 = row0 + (size_t)sx0 * 4;
			const u8 *p01 = row0 + (size_t)sx1 * 4;
			const u8 *p10 = row1 + (size_t)sx0 * 4;
			const u8 *p11 = row1 + (size_t)sx1 * 4;
			s32 b = (p00[0] + p01[0] + p10[0] + p11[0] + 2) >> 2;
			s32 g = (p00[1] + p01[1] + p10[1] + p11[1] + 2) >> 2;
			s32 r = (p00[2] + p01[2] + p10[2] + p11[2] + 2) >> 2;
			s32 c;

			if (is_cr)
				c = (128 * r - 107 * g - 21 * b + 32768) >> 8;
			else
				c = (-43 * r - 85 * g + 128 * b + 32768) >> 8;

			block[dy * 8 + dx] = clamp(c, 0, 255) - 128;
		}
	}
}

static int jpeg_encode_once(const u8 *src, unsigned int src_pitch,
			    unsigned int width, unsigned int height,
			    u8 *dst, size_t dst_cap,
			    unsigned int quality, size_t *out_len)
{
	struct xfz1986_bit_writer bw = {
		.dst = dst,
		.cap = dst_cap,
	};
	unsigned int mcu_x, mcu_y;
	unsigned int mcu_w = (width + 15) / 16;
	unsigned int mcu_h = (height + 15) / 16;
	s16 prev_dc[3] = { 0, 0, 0 };
	u8 qtable_zz[2][64];
	s32 block[64];

	jpeg_build_qtable(qtable_zz[0], std_luma_qt, quality);
	jpeg_build_qtable(qtable_zz[1], std_chroma_qt, quality);

	jpeg_emit_headers(&bw, width, height, qtable_zz);
	if (bw.overflow)
		return -ENOSPC;

	for (mcu_y = 0; mcu_y < mcu_h; mcu_y++) {
		unsigned int y0 = mcu_y * 16;

		for (mcu_x = 0; mcu_x < mcu_w; mcu_x++) {
			unsigned int x0 = mcu_x * 16;
			unsigned int by, bx;

			for (by = 0; by < 2; by++) {
				for (bx = 0; bx < 2; bx++) {
					jpeg_load_luma_block(block, src,
							     src_pitch,
							     width, height,
							     x0 + bx * 8,
							     y0 + by * 8);
					jpeg_encode_block(&bw, block,
							  qtable_zz[0],
							  &prev_dc[0], false);
				}
			}

			jpeg_load_chroma_block(block, src, src_pitch,
					       width, height, x0, y0, false);
			jpeg_encode_block(&bw, block, qtable_zz[1],
					  &prev_dc[1], true);

			jpeg_load_chroma_block(block, src, src_pitch,
					       width, height, x0, y0, true);
			jpeg_encode_block(&bw, block, qtable_zz[1],
					  &prev_dc[2], true);

			if (bw.overflow)
				return -ENOSPC;
		}
	}

	bw_flush_ones(&bw);
	bw_put_raw_be16(&bw, 0xffd9);
	if (bw.overflow)
		return -ENOSPC;

	*out_len = bw.pos;
	return 0;
}

int xfz1986_jpeg_encode_xrgb8888(const u8 *src, unsigned int src_pitch,
				 unsigned int width, unsigned int height,
				 u8 *dst, size_t dst_cap,
				 unsigned int quality_pct, size_t *out_len)
{
	unsigned int quality;
	int ret;

	if (!src || !dst || !out_len)
		return -EINVAL;
	if (!width || !height || width > JPEG_MAX_DIM || height > JPEG_MAX_DIM)
		return -EINVAL;
	if (src_pitch < width * 4)
		return -EINVAL;

	quality = clamp(quality_pct, 1U, 100U);

	for (;;) {
		ret = jpeg_encode_once(src, src_pitch, width, height,
				       dst, dst_cap, quality, out_len);
		if (!ret)
			return 0;
		if (ret != -ENOSPC || quality <= JPEG_MIN_ADAPT_QUALITY)
			return ret;

		quality = quality > JPEG_MIN_ADAPT_QUALITY + JPEG_ADAPT_STEP ?
			  quality - JPEG_ADAPT_STEP : JPEG_MIN_ADAPT_QUALITY;
	}
}
