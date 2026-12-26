// SPDX-License-Identifier: GPL-2.0
/*
 * xfz1986 v2.0 USB display protocol parser and URB transport helpers.
 */

#include <linux/ctype.h>
#include <linux/minmax.h>
#include <linux/overflow.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/unaligned.h>
#include <linux/usb.h>

#include "xfz1986.h"

static bool is_sep(char c)
{
	return !isalnum((unsigned char)c);
}

static bool is_token_end(char c)
{
	return !c || is_sep(c);
}

static bool parse_u32_prefix(const char **pp, u32 *out)
{
	const char *p = *pp;
	u64 val = 0;

	if (!isdigit((unsigned char)*p))
		return false;

	while (isdigit((unsigned char)*p)) {
		if (val <= U32_MAX)
			val = val * 10 + (*p - '0');
		p++;
	}

	*out = val > U32_MAX ? U32_MAX : (u32)val;
	*pp = p;

	return true;
}

static bool parse_res_token(const char **pp, unsigned int *w_out,
			    unsigned int *h_out)
{
	const char *p = *pp;
	u32 w, h;

	if (*p != 'R')
		return false;
	p++;

	if (!parse_u32_prefix(&p, &w))
		return false;

	if (*p != 'x' && *p != 'X')
		return false;
	p++;

	if (!parse_u32_prefix(&p, &h))
		return false;

	*pp = p;

	if (!w || !h || w > XFZ1986_MAX_DIM || h > XFZ1986_MAX_DIM)
		return false;

	*w_out = w;
	*h_out = h;

	return true;
}

static bool parse_caps_string(const char *str, struct xfz1986_caps *caps)
{
	const char *p = str;
	bool has_res = false;
	bool has_enc = false;

	if (!str || !*str)
		return false;

	memset(caps, 0, sizeof(*caps));
	caps->enc = XFZ1986_ENC_JPEG;
	caps->jpeg_quality = XFZ1986_DEFAULT_JPEG_QUALITY;
	caps->fps = XFZ1986_DEFAULT_FPS;

	while (*p) {
		while (*p && is_sep(*p))
			p++;
		if (!*p)
			break;

		if (*p == 'R' && isdigit((unsigned char)p[1])) {
			const char *end = p;
			unsigned int w, h;

			if (!has_res && parse_res_token(&end, &w, &h) &&
			    is_token_end(*end)) {
				caps->width = w;
				caps->height = h;
				has_res = true;
				p = end;
				continue;
			}
		} else if (!strncmp(p, "Ejpg", 4)) {
			const char *end = p + 4;
			bool has_q;
			u32 q = 0;

			has_q = parse_u32_prefix(&end, &q);
			if (is_token_end(*end)) {
				if (!has_enc) {
					caps->enc = XFZ1986_ENC_JPEG;
					if (has_q && q >= 1 && q <= 10)
						caps->jpeg_quality = q * 10;
					else if (has_q && q > 10)
						caps->jpeg_quality =
							min_t(u32, q, 100);
					else
						caps->jpeg_quality =
							XFZ1986_DEFAULT_JPEG_QUALITY;
					has_enc = true;
				}
				p = end;
				continue;
			}
		} else if (!strncmp(p, "Ergb16", 6) && is_token_end(p[6])) {
			p += 6;
			if (!has_enc) {
				caps->enc = XFZ1986_ENC_RGB565;
				has_enc = true;
			}
			continue;
		} else if (!strncmp(p, "Ergb32", 6) && is_token_end(p[6])) {
			p += 6;
			if (!has_enc) {
				caps->enc = XFZ1986_ENC_RGB888;
				has_enc = true;
			}
			continue;
		} else if (!strncmp(p, "Fps", 3) && isdigit((unsigned char)p[3])) {
			const char *end = p + 3;
			u32 fps;

			if (parse_u32_prefix(&end, &fps) &&
			    is_token_end(*end)) {
				caps->fps = clamp_t(u32, fps, XFZ1986_MIN_FPS,
						    XFZ1986_MAX_FPS);
				p = end;
				continue;
			}
		} else if (!strncmp(p, "Bl", 2) && isdigit((unsigned char)p[2])) {
			const char *end = p + 2;
			u32 bl_kib;

			if (parse_u32_prefix(&end, &bl_kib) &&
			    is_token_end(*end)) {
				u64 bytes = (u64)bl_kib * SZ_1K;

				bytes = min_t(u64, bytes, XFZ1986_MAX_BL_BYTES);
				caps->max_payload =
					clamp_t(size_t, bytes,
						XFZ1986_MIN_BL_BYTES,
						XFZ1986_MAX_BL_BYTES);
				caps->has_bl = true;
				p = end;
				continue;
			}
		}

		while (*p && !is_sep(*p))
			p++;
	}

	if (!has_res)
		return false;

	if (!caps->has_bl) {
		size_t pixels = (size_t)caps->width * caps->height;
		size_t fallback;

		if (caps->enc == XFZ1986_ENC_JPEG)
			fallback = min_t(size_t, size_mul(pixels, 2), SZ_512K);
		else
			fallback = min_t(size_t, size_mul(pixels, 3), SZ_4M);

		caps->max_payload = clamp_t(size_t, fallback,
					    XFZ1986_MIN_BL_BYTES,
					    XFZ1986_MAX_BL_BYTES);
	}

	return true;
}

int xfz1986_discover_caps(struct usb_interface *intf,
			  struct xfz1986_caps *caps)
{
	struct usb_device *udev = interface_to_usbdev(intf);
	const char *intf_str = intf->cur_altsetting->string;
	const char *prod_str = udev->product;

	if (intf_str && parse_caps_string(intf_str, caps))
		return 0;

	if (prod_str && parse_caps_string(prod_str, caps))
		return 0;

	return -ENODEV;
}

static void xfz1986_build_header(u8 *hdr, u8 type, u16 width, u16 height,
				 unsigned int frame_id, size_t payload_len)
{
	u32 meta;

	put_unaligned_le16(0, hdr + 0);		/* crc16 */
	hdr[2] = type;				/* encoding type */
	hdr[3] = 0;				/* cmd */
	put_unaligned_le16(0, hdr + 4);		/* x */
	put_unaligned_le16(0, hdr + 6);		/* y */
	put_unaligned_le16(width, hdr + 8);	/* width */
	put_unaligned_le16(height, hdr + 10);	/* height */

	meta = (frame_id & 0x3ffU) | ((u32)(payload_len & 0x3fffffU) << 10);
	put_unaligned_le32(meta, hdr + 12);
}

static void xfz1986_urb_complete(struct urb *urb)
{
	struct xfz1986_urb_ctx *uctx = urb->context;
	struct xfz1986_device *xdev = uctx->xdev;
	unsigned long flags;

	if (urb->status &&
	    urb->status != -ENOENT &&
	    urb->status != -ECONNRESET &&
	    urb->status != -ESHUTDOWN &&
	    urb->status != -ENODEV)
		dev_err_ratelimited(&xdev->intf->dev,
				    "USB bulk transfer failed: %d\n",
				    urb->status);

	spin_lock_irqsave(&xdev->urb_lock, flags);
	list_add_tail(&uctx->list, &xdev->free_urbs);
	spin_unlock_irqrestore(&xdev->urb_lock, flags);
}

int xfz1986_urbs_alloc(struct xfz1986_device *xdev)
{
	size_t buf_size = XFZ1986_HDR_SIZE + xdev->max_frame_size;
	unsigned int i;

	INIT_LIST_HEAD(&xdev->free_urbs);
	xdev->num_urbs = 0;

	for (i = 0; i < XFZ1986_NUM_URBS; i++) {
		struct xfz1986_urb_ctx *uctx = &xdev->urbs[i];
		dma_addr_t dma = 0;
		struct urb *urb;
		u8 *buf;
		bool coherent = true;

		urb = usb_alloc_urb(0, GFP_KERNEL);
		if (!urb)
			break;

		buf = usb_alloc_coherent(xdev->udev, buf_size, GFP_KERNEL, &dma);
		if (!buf) {
			coherent = false;
			buf = kmalloc(buf_size, GFP_KERNEL);
			if (!buf) {
				usb_free_urb(urb);
				break;
			}
		}

		INIT_LIST_HEAD(&uctx->list);
		uctx->xdev = xdev;
		uctx->urb = urb;
		uctx->buf = buf;
		uctx->dma = dma;
		uctx->buf_size = buf_size;
		uctx->dma_coherent = coherent;

		list_add_tail(&uctx->list, &xdev->free_urbs);
		xdev->num_urbs++;
	}

	if (xdev->num_urbs == 0)
		return -ENOMEM;

	return 0;
}

void xfz1986_urbs_free(struct xfz1986_device *xdev)
{
	unsigned long flags;
	unsigned int i;

	for (i = 0; i < XFZ1986_NUM_URBS; i++) {
		struct xfz1986_urb_ctx *uctx = &xdev->urbs[i];

		if (uctx->buf) {
			if (uctx->dma_coherent)
				usb_free_coherent(xdev->udev, uctx->buf_size,
						  uctx->buf, uctx->dma);
			else
				kfree(uctx->buf);
			uctx->buf = NULL;
		}
		usb_free_urb(uctx->urb);
		uctx->urb = NULL;
		uctx->buf_size = 0;
		uctx->dma = 0;
		uctx->dma_coherent = false;
	}

	spin_lock_irqsave(&xdev->urb_lock, flags);
	INIT_LIST_HEAD(&xdev->free_urbs);
	xdev->num_urbs = 0;
	spin_unlock_irqrestore(&xdev->urb_lock, flags);
}

struct xfz1986_urb_ctx *xfz1986_urb_acquire(struct xfz1986_device *xdev)
{
	struct xfz1986_urb_ctx *uctx = NULL;
	unsigned long flags;

	spin_lock_irqsave(&xdev->urb_lock, flags);
	if (!list_empty(&xdev->free_urbs)) {
		uctx = list_first_entry(&xdev->free_urbs,
					struct xfz1986_urb_ctx, list);
		list_del_init(&uctx->list);
	}
	spin_unlock_irqrestore(&xdev->urb_lock, flags);

	return uctx;
}

void xfz1986_urb_release(struct xfz1986_urb_ctx *uctx)
{
	struct xfz1986_device *xdev = uctx->xdev;
	unsigned long flags;

	spin_lock_irqsave(&xdev->urb_lock, flags);
	list_add_tail(&uctx->list, &xdev->free_urbs);
	spin_unlock_irqrestore(&xdev->urb_lock, flags);
}

int xfz1986_urb_submit(struct xfz1986_urb_ctx *uctx, u8 type,
		       u16 width, u16 height, size_t payload_len)
{
	struct xfz1986_device *xdev = uctx->xdev;
	size_t total_len;
	int ret;

	if (payload_len > xdev->max_frame_size ||
	    payload_len > XFZ1986_MAX_BL_BYTES)
		return -EMSGSIZE;

	total_len = XFZ1986_HDR_SIZE + payload_len;
	xfz1986_build_header(uctx->buf, type, width, height,
			     xdev->frame_id++, payload_len);

	usb_fill_bulk_urb(uctx->urb, xdev->udev, xdev->bulk_out_pipe,
			  uctx->buf, total_len, xfz1986_urb_complete, uctx);
	uctx->urb->transfer_flags = URB_ZERO_PACKET;
	if (uctx->dma_coherent) {
		uctx->urb->transfer_dma = uctx->dma;
		uctx->urb->transfer_flags |= URB_NO_TRANSFER_DMA_MAP;
	}

	usb_anchor_urb(uctx->urb, &xdev->submitted);
	ret = usb_submit_urb(uctx->urb, GFP_KERNEL);
	if (ret) {
		usb_unanchor_urb(uctx->urb);
		xfz1986_urb_release(uctx);
		return ret;
	}

	return 0;
}
