/* SPDX-License-Identifier: GPL-2.0 */
#ifndef __XFZ1986_H__
#define __XFZ1986_H__

#include <linux/ktime.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/sizes.h>
#include <linux/spinlock.h>
#include <linux/types.h>
#include <linux/usb.h>
#include <linux/workqueue.h>

#include <drm/drm_connector.h>
#include <drm/drm_crtc.h>
#include <drm/drm_device.h>
#include <drm/drm_encoder.h>
#include <drm/drm_modes.h>
#include <drm/drm_plane.h>

#define XFZ1986_HDR_SIZE		16
#define XFZ1986_TYPE_RGB565		0
#define XFZ1986_TYPE_RGB888		1
#define XFZ1986_TYPE_JPEG		3

#define XFZ1986_NUM_URBS		3
#define XFZ1986_MAX_DIM			4096
#define XFZ1986_MIN_FPS			1
#define XFZ1986_MAX_FPS			120
#define XFZ1986_DEFAULT_FPS		60
#define XFZ1986_DEFAULT_JPEG_QUALITY	60
#define XFZ1986_MIN_BL_BYTES		4096
#define XFZ1986_MAX_BL_BYTES		(SZ_4M - XFZ1986_HDR_SIZE)
#define XFZ1986_MAX_SHADOW_BYTES	SZ_16M

enum xfz1986_encoding {
	XFZ1986_ENC_RGB565 = 0,
	XFZ1986_ENC_RGB888,
	XFZ1986_ENC_JPEG,
};

struct xfz1986_caps {
	unsigned int width;
	unsigned int height;
	enum xfz1986_encoding enc;
	unsigned int jpeg_quality;
	unsigned int fps;
	size_t max_payload;
	bool has_bl;
};

struct xfz1986_device;

struct xfz1986_urb_ctx {
	struct list_head list;
	struct xfz1986_device *xdev;
	struct urb *urb;
	u8 *buf;
	dma_addr_t dma;
	size_t buf_size;
	bool dma_coherent;
};

struct xfz1986_device {
	struct drm_device drm;
	struct drm_plane plane;
	struct drm_crtc crtc;
	struct drm_encoder encoder;
	struct drm_connector connector;
	struct drm_display_mode mode;

	struct usb_interface *intf;
	struct usb_device *udev;
	unsigned int bulk_out_pipe;
	unsigned int max_pkt;

	struct xfz1986_caps caps;
	size_t max_frame_size;

	struct usb_anchor submitted;
	spinlock_t urb_lock; /* protects free_urbs list */
	struct list_head free_urbs;
	struct xfz1986_urb_ctx urbs[XFZ1986_NUM_URBS];
	unsigned int num_urbs;
	unsigned int frame_id;

	struct mutex shadow_lock; /* protects shadow_buf and frame state */
	u8 *shadow_buf;
	unsigned int shadow_pitch;
	bool shadow_dirty;
	bool display_enabled;
	ktime_t last_send;

	struct delayed_work work;
};

static inline struct xfz1986_device *to_xfz1986_device(struct drm_device *drm)
{
	return container_of(drm, struct xfz1986_device, drm);
}

int xfz1986_discover_caps(struct usb_interface *intf,
			  struct xfz1986_caps *caps);
int xfz1986_urbs_alloc(struct xfz1986_device *xdev);
void xfz1986_urbs_free(struct xfz1986_device *xdev);
struct xfz1986_urb_ctx *xfz1986_urb_acquire(struct xfz1986_device *xdev);
void xfz1986_urb_release(struct xfz1986_urb_ctx *uctx);
int xfz1986_urb_submit(struct xfz1986_urb_ctx *uctx, u8 type,
		       u16 width, u16 height, size_t payload_len);

int xfz1986_jpeg_encode_xrgb8888(const u8 *src, unsigned int src_pitch,
				 unsigned int width, unsigned int height,
				 u8 *dst, size_t dst_cap,
				 unsigned int quality_pct, size_t *out_len);

#endif /* __XFZ1986_H__ */
