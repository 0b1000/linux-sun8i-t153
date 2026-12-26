// SPDX-License-Identifier: GPL-2.0
/*
 * DRM driver for xfz1986 v2.0 USB displays.
 */

#include <linux/dma-mapping.h>
#include <linux/iosys-map.h>
#include <linux/jiffies.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/minmax.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/overflow.h>
#include <linux/unaligned.h>
#include <linux/usb.h>
#include <linux/workqueue.h>

#include <drm/clients/drm_client_setup.h>
#include <drm/drm_atomic.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_crtc_helper.h>
#include <drm/drm_damage_helper.h>
#include <drm/drm_drv.h>
#include <drm/drm_fbdev_shmem.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem_atomic_helper.h>
#include <drm/drm_gem_framebuffer_helper.h>
#include <drm/drm_gem_shmem_helper.h>
#include <drm/drm_managed.h>
#include <drm/drm_modes.h>
#include <drm/drm_probe_helper.h>
#include <drm/drm_rect.h>

#include "xfz1986.h"

static void xfz1986_encode_rgb565(const u8 *src, unsigned int src_pitch,
				  unsigned int width, unsigned int height,
				  u8 *dst, size_t *out_len)
{
	unsigned int x, y;
	u8 *p = dst;

	for (y = 0; y < height; y++) {
		const u8 *row = src + (size_t)y * src_pitch;

		for (x = 0; x < width; x++) {
			u32 pix = get_unaligned_le32(row + x * 4);
			u16 rgb565 = ((pix >> 8) & 0xf800U) |
				     ((pix >> 5) & 0x07e0U) |
				     ((pix >> 3) & 0x001fU);

			put_unaligned_le16(rgb565, p);
			p += 2;
		}
	}

	*out_len = (size_t)(p - dst);
}

static void xfz1986_encode_rgb888(const u8 *src, unsigned int src_pitch,
				  unsigned int width, unsigned int height,
				  u8 *dst, size_t *out_len)
{
	unsigned int x, y;
	u8 *p = dst;

	for (y = 0; y < height; y++) {
		const u8 *row = src + (size_t)y * src_pitch;

		for (x = 0; x < width; x++) {
			u32 pix = get_unaligned_le32(row + x * 4);

			p[0] = (pix >> 16) & 0xffU;
			p[1] = (pix >> 8) & 0xffU;
			p[2] = pix & 0xffU;
			p += 3;
		}
	}

	*out_len = (size_t)(p - dst);
}

static unsigned long xfz1986_frame_delay_jiffies(struct xfz1986_device *xdev)
{
	s64 interval_ns = div_u64(NSEC_PER_SEC, xdev->caps.fps);
	s64 elapsed_ns;
	s64 remain_ns;

	if (!ktime_to_ns(xdev->last_send))
		return 0;

	elapsed_ns = ktime_to_ns(ktime_sub(ktime_get(), xdev->last_send));
	if (elapsed_ns >= interval_ns)
		return 0;

	remain_ns = interval_ns - elapsed_ns;
	return usecs_to_jiffies(DIV_ROUND_UP_ULL(remain_ns, NSEC_PER_USEC));
}

static void xfz1986_frame_work(struct work_struct *work)
{
	struct xfz1986_device *xdev =
		container_of(work, struct xfz1986_device, work.work);
	struct xfz1986_urb_ctx *uctx;
	unsigned long delay;
	size_t payload_len = 0;
	u8 wire_type;
	int idx, ret = 0;

	if (!drm_dev_enter(&xdev->drm, &idx))
		return;

	mutex_lock(&xdev->shadow_lock);
	if (!xdev->display_enabled || !xdev->shadow_dirty || !xdev->shadow_buf) {
		mutex_unlock(&xdev->shadow_lock);
		goto out_exit;
	}

	delay = xfz1986_frame_delay_jiffies(xdev);
	if (delay) {
		mutex_unlock(&xdev->shadow_lock);
		schedule_delayed_work(&xdev->work, delay);
		goto out_exit;
	}

	uctx = xfz1986_urb_acquire(xdev);
	if (!uctx) {
		mutex_unlock(&xdev->shadow_lock);
		schedule_delayed_work(&xdev->work, msecs_to_jiffies(2));
		goto out_exit;
	}

	xdev->shadow_dirty = false;

	switch (xdev->caps.enc) {
	case XFZ1986_ENC_RGB565:
		wire_type = XFZ1986_TYPE_RGB565;
		xfz1986_encode_rgb565(xdev->shadow_buf, xdev->shadow_pitch,
				      xdev->caps.width, xdev->caps.height,
				      uctx->buf + XFZ1986_HDR_SIZE,
				      &payload_len);
		break;
	case XFZ1986_ENC_RGB888:
		wire_type = XFZ1986_TYPE_RGB888;
		xfz1986_encode_rgb888(xdev->shadow_buf, xdev->shadow_pitch,
				      xdev->caps.width, xdev->caps.height,
				      uctx->buf + XFZ1986_HDR_SIZE,
				      &payload_len);
		break;
	case XFZ1986_ENC_JPEG:
	default:
		wire_type = XFZ1986_TYPE_JPEG;
		ret = xfz1986_jpeg_encode_xrgb8888(xdev->shadow_buf,
						   xdev->shadow_pitch,
						   xdev->caps.width,
						   xdev->caps.height,
						   uctx->buf + XFZ1986_HDR_SIZE,
						   xdev->max_frame_size,
						   xdev->caps.jpeg_quality,
						   &payload_len);
		break;
	}

	if (!ret)
		xdev->last_send = ktime_get();

	mutex_unlock(&xdev->shadow_lock);

	if (ret) {
		xfz1986_urb_release(uctx);
		dev_err_ratelimited(&xdev->intf->dev,
				    "Frame encode failed: %d\n", ret);
		goto out_exit;
	}

	ret = xfz1986_urb_submit(uctx, wire_type, xdev->caps.width,
				 xdev->caps.height, payload_len);
	if (ret && ret != -ENODEV && ret != -ESHUTDOWN && ret != -ECONNRESET)
		dev_err_ratelimited(&xdev->intf->dev,
				    "Frame submit failed: %d\n", ret);

out_exit:
	drm_dev_exit(idx);
}

static int xfz1986_plane_atomic_check(struct drm_plane *plane,
				      struct drm_atomic_commit *state)
{
	struct drm_plane_state *new_plane_state =
		drm_atomic_get_new_plane_state(state, plane);
	struct drm_crtc_state *crtc_state = NULL;

	if (new_plane_state->crtc)
		crtc_state = drm_atomic_get_new_crtc_state(state,
							   new_plane_state->crtc);

	return drm_atomic_helper_check_plane_state(new_plane_state, crtc_state,
						   DRM_PLANE_NO_SCALING,
						   DRM_PLANE_NO_SCALING,
						   false, false);
}

static void xfz1986_plane_atomic_update(struct drm_plane *plane,
					struct drm_atomic_commit *state)
{
	struct drm_device *drm = plane->dev;
	struct xfz1986_device *xdev = to_xfz1986_device(drm);
	struct drm_plane_state *old_state =
		drm_atomic_get_old_plane_state(state, plane);
	struct drm_plane_state *new_state =
		drm_atomic_get_new_plane_state(state, plane);
	struct drm_shadow_plane_state *shadow_plane_state =
		to_drm_shadow_plane_state(new_state);
	struct drm_framebuffer *fb = new_state->fb;
	struct drm_atomic_helper_damage_iter iter;
	struct drm_rect damage;
	unsigned long delay = 0;
	bool updated = false;
	bool schedule = false;
	int src_x, src_y;
	int idx, ret;

	if (!new_state->crtc || !new_state->visible || !fb)
		return;

	if (!drm_dev_enter(drm, &idx))
		return;

	ret = drm_gem_fb_begin_cpu_access(fb, DMA_FROM_DEVICE);
	if (ret)
		goto out_exit;

	mutex_lock(&xdev->shadow_lock);
	if (!xdev->shadow_buf) {
		mutex_unlock(&xdev->shadow_lock);
		goto out_end_cpu;
	}

	src_x = new_state->src.x1 >> 16;
	src_y = new_state->src.y1 >> 16;

	drm_atomic_helper_damage_iter_init(&iter, old_state, new_state);
	drm_atomic_for_each_plane_damage(&iter, &damage) {
		int fx1 = max(damage.x1, 0);
		int fy1 = max(damage.y1, 0);
		int fx2 = min_t(int, damage.x2, fb->width);
		int fy2 = min_t(int, damage.y2, fb->height);
		int dx1 = fx1 - src_x;
		int dy1 = fy1 - src_y;
		int dx2 = fx2 - src_x;
		int dy2 = fy2 - src_y;
		unsigned int row_bytes, rows, row;

		if (dx1 < 0) {
			fx1 -= dx1;
			dx1 = 0;
		}
		if (dy1 < 0) {
			fy1 -= dy1;
			dy1 = 0;
		}
		if (dx2 > (int)xdev->caps.width)
			dx2 = xdev->caps.width;
		if (dy2 > (int)xdev->caps.height)
			dy2 = xdev->caps.height;

		if (dx2 <= dx1 || dy2 <= dy1)
			continue;

		row_bytes = (unsigned int)(dx2 - dx1) * 4;
		rows = (unsigned int)(dy2 - dy1);
		for (row = 0; row < rows; row++) {
			size_t src_off = (size_t)(fy1 + row) * fb->pitches[0] +
					 (size_t)fx1 * 4;
			size_t dst_off = (size_t)(dy1 + row) *
					 xdev->shadow_pitch + (size_t)dx1 * 4;

			iosys_map_memcpy_from(xdev->shadow_buf + dst_off,
					      &shadow_plane_state->data[0],
					      src_off, row_bytes);
		}
		updated = true;
	}

	if (updated) {
		xdev->shadow_dirty = true;
		if (xdev->display_enabled) {
			delay = xfz1986_frame_delay_jiffies(xdev);
			schedule = true;
		}
	}
	mutex_unlock(&xdev->shadow_lock);

	if (schedule)
		schedule_delayed_work(&xdev->work, delay);

out_end_cpu:
	drm_gem_fb_end_cpu_access(fb, DMA_FROM_DEVICE);
out_exit:
	drm_dev_exit(idx);
}

static void xfz1986_crtc_atomic_enable(struct drm_crtc *crtc,
				       struct drm_atomic_commit *state)
{
	struct xfz1986_device *xdev = to_xfz1986_device(crtc->dev);
	unsigned long delay = 0;
	bool schedule = false;
	int idx;

	if (!drm_dev_enter(&xdev->drm, &idx))
		return;

	mutex_lock(&xdev->shadow_lock);
	xdev->display_enabled = true;
	if (xdev->shadow_dirty) {
		delay = xfz1986_frame_delay_jiffies(xdev);
		schedule = true;
	}
	mutex_unlock(&xdev->shadow_lock);

	if (schedule)
		schedule_delayed_work(&xdev->work, delay);

	drm_dev_exit(idx);
}

static void xfz1986_crtc_atomic_disable(struct drm_crtc *crtc,
					struct drm_atomic_commit *state)
{
	struct xfz1986_device *xdev = to_xfz1986_device(crtc->dev);
	int idx;

	if (!drm_dev_enter(&xdev->drm, &idx))
		return;

	mutex_lock(&xdev->shadow_lock);
	xdev->display_enabled = false;
	xdev->shadow_dirty = false;
	mutex_unlock(&xdev->shadow_lock);

	cancel_delayed_work_sync(&xdev->work);

	drm_dev_exit(idx);
}

static enum drm_mode_status
xfz1986_crtc_mode_valid(struct drm_crtc *crtc,
			const struct drm_display_mode *mode)
{
	struct xfz1986_device *xdev = to_xfz1986_device(crtc->dev);

	return drm_crtc_helper_mode_valid_fixed(crtc, mode, &xdev->mode);
}

static int xfz1986_connector_get_modes(struct drm_connector *connector)
{
	struct xfz1986_device *xdev = to_xfz1986_device(connector->dev);

	return drm_connector_helper_get_modes_fixed(connector, &xdev->mode);
}

static const struct drm_plane_helper_funcs xfz1986_plane_helper_funcs = {
	DRM_GEM_SHADOW_PLANE_HELPER_FUNCS,
	.atomic_check = xfz1986_plane_atomic_check,
	.atomic_update = xfz1986_plane_atomic_update,
};

static const struct drm_plane_funcs xfz1986_plane_funcs = {
	.update_plane = drm_atomic_helper_update_plane,
	.disable_plane = drm_atomic_helper_disable_plane,
	.destroy = drm_plane_cleanup,
	DRM_GEM_SHADOW_PLANE_FUNCS,
};

static const struct drm_crtc_helper_funcs xfz1986_crtc_helper_funcs = {
	.mode_valid = xfz1986_crtc_mode_valid,
	.atomic_check = drm_crtc_helper_atomic_check,
	.atomic_enable = xfz1986_crtc_atomic_enable,
	.atomic_disable = xfz1986_crtc_atomic_disable,
};

static const struct drm_crtc_funcs xfz1986_crtc_funcs = {
	.reset = drm_atomic_helper_crtc_reset,
	.destroy = drm_crtc_cleanup,
	.set_config = drm_atomic_helper_set_config,
	.page_flip = drm_atomic_helper_page_flip,
	.atomic_duplicate_state = drm_atomic_helper_crtc_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_crtc_destroy_state,
};

static const struct drm_encoder_funcs xfz1986_encoder_funcs = {
	.destroy = drm_encoder_cleanup,
};

static const struct drm_connector_helper_funcs xfz1986_connector_helper_funcs = {
	.get_modes = xfz1986_connector_get_modes,
};

static const struct drm_connector_funcs xfz1986_connector_funcs = {
	.fill_modes = drm_helper_probe_single_connector_modes,
	.destroy = drm_connector_cleanup,
	.reset = drm_atomic_helper_connector_reset,
	.atomic_duplicate_state = drm_atomic_helper_connector_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_connector_destroy_state,
};

static const struct drm_mode_config_funcs xfz1986_mode_config_funcs = {
	.fb_create = drm_gem_fb_create_with_dirty,
	.atomic_check = drm_atomic_helper_check,
	.atomic_commit = drm_atomic_helper_commit,
};

static const u32 xfz1986_plane_formats[] = {
	DRM_FORMAT_XRGB8888,
};

static const u64 xfz1986_plane_modifiers[] = {
	DRM_FORMAT_MOD_LINEAR,
	DRM_FORMAT_MOD_INVALID,
};

DEFINE_DRM_GEM_FOPS(xfz1986_fops);

static const struct drm_driver xfz1986_drm_driver = {
	.driver_features	= DRIVER_MODESET | DRIVER_GEM | DRIVER_ATOMIC,
	.fops			= &xfz1986_fops,
	DRM_GEM_SHMEM_DRIVER_OPS,
	DRM_FBDEV_SHMEM_DRIVER_OPS,

	.name			= "xfz1986",
	.desc			= "xfz1986 USB Display",
	.major			= 1,
	.minor			= 0,
};

static void xfz1986_release_resources(void *data)
{
	struct xfz1986_device *xdev = data;

	cancel_delayed_work_sync(&xdev->work);
	usb_kill_anchored_urbs(&xdev->submitted);
	xfz1986_urbs_free(xdev);

	mutex_lock(&xdev->shadow_lock);
	kvfree(xdev->shadow_buf);
	xdev->shadow_buf = NULL;
	mutex_unlock(&xdev->shadow_lock);
}

static int xfz1986_compute_frame_size(struct device *dev,
				      const struct xfz1986_caps *caps,
				      size_t *out_size)
{
	size_t pixels = (size_t)caps->width * caps->height;
	size_t raw_bytes;

	switch (caps->enc) {
	case XFZ1986_ENC_RGB565:
		raw_bytes = size_mul(pixels, 2);
		if (raw_bytes > XFZ1986_MAX_BL_BYTES) {
			dev_err(dev, "RGB565 frame too large: %zu bytes\n",
				raw_bytes);
			return -E2BIG;
		}
		if (caps->has_bl && raw_bytes > caps->max_payload)
			dev_warn(dev,
				 "RGB565 frame (%zu) exceeds Bl limit (%zu)\n",
				 raw_bytes, caps->max_payload);
		*out_size = raw_bytes;
		return 0;
	case XFZ1986_ENC_RGB888:
		raw_bytes = size_mul(pixels, 3);
		if (raw_bytes > XFZ1986_MAX_BL_BYTES) {
			dev_err(dev, "RGB888 frame too large: %zu bytes\n",
				raw_bytes);
			return -E2BIG;
		}
		if (caps->has_bl && raw_bytes > caps->max_payload)
			dev_warn(dev,
				 "RGB888 frame (%zu) exceeds Bl limit (%zu)\n",
				 raw_bytes, caps->max_payload);
		*out_size = raw_bytes;
		return 0;
	case XFZ1986_ENC_JPEG:
		*out_size = clamp_t(size_t, caps->max_payload,
				    XFZ1986_MIN_BL_BYTES,
				    XFZ1986_MAX_BL_BYTES);
		return 0;
	default:
		return -EINVAL;
	}
}

static void xfz1986_init_mode(struct xfz1986_device *xdev)
{
	unsigned int w = xdev->caps.width;
	unsigned int h = xdev->caps.height;
	u32 clock = (u32)div_u64((u64)w * h * xdev->caps.fps, 1000);

	memset(&xdev->mode, 0, sizeof(xdev->mode));
	xdev->mode.clock = max_t(u32, clock, 1);
	xdev->mode.hdisplay = w;
	xdev->mode.hsync_start = w;
	xdev->mode.hsync_end = w;
	xdev->mode.htotal = w;
	xdev->mode.vdisplay = h;
	xdev->mode.vsync_start = h;
	xdev->mode.vsync_end = h;
	xdev->mode.vtotal = h;
	xdev->mode.width_mm = DRM_MODE_RES_MM(w, 96);
	xdev->mode.height_mm = DRM_MODE_RES_MM(h, 96);
	xdev->mode.type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED;
	drm_mode_set_name(&xdev->mode);
}

static int xfz1986_probe(struct usb_interface *intf,
			 const struct usb_device_id *id)
{
	struct usb_endpoint_descriptor *bulk_out;
	struct device *dev = &intf->dev;
	struct xfz1986_device *xdev;
	struct xfz1986_caps caps;
	struct drm_device *drm;
	struct device *dma_dev;
	size_t shadow_size;
	int ret;

	ret = usb_find_bulk_out_endpoint(intf->cur_altsetting, &bulk_out);
	if (ret) {
		dev_err(dev, "No bulk OUT endpoint found\n");
		return ret;
	}

	ret = xfz1986_discover_caps(intf, &caps);
	if (ret) {
		dev_dbg(dev, "No valid xfz1986 capability string\n");
		return ret;
	}

	shadow_size = size_mul(size_mul(caps.width, caps.height), 4);
	if (shadow_size > XFZ1986_MAX_SHADOW_BYTES) {
		dev_err(dev, "Display resolution %ux%u exceeds shadow limit\n",
			caps.width, caps.height);
		return -E2BIG;
	}

	xdev = devm_drm_dev_alloc(dev, &xfz1986_drm_driver,
				  struct xfz1986_device, drm);
	if (IS_ERR(xdev))
		return PTR_ERR(xdev);

	drm = &xdev->drm;
	xdev->intf = intf;
	xdev->udev = interface_to_usbdev(intf);
	xdev->bulk_out_pipe = usb_sndbulkpipe(xdev->udev,
					      usb_endpoint_num(bulk_out));
	xdev->max_pkt = usb_endpoint_maxp(bulk_out);
	xdev->caps = caps;

	ret = xfz1986_compute_frame_size(dev, &xdev->caps,
					 &xdev->max_frame_size);
	if (ret)
		return ret;

	init_usb_anchor(&xdev->submitted);
	spin_lock_init(&xdev->urb_lock);
	INIT_LIST_HEAD(&xdev->free_urbs);
	INIT_DELAYED_WORK(&xdev->work, xfz1986_frame_work);

	ret = drmm_mutex_init(drm, &xdev->shadow_lock);
	if (ret)
		return ret;

	ret = devm_add_action_or_reset(dev, xfz1986_release_resources, xdev);
	if (ret)
		return ret;

	xdev->shadow_pitch = caps.width * 4;
	xdev->shadow_buf = kvzalloc(shadow_size, GFP_KERNEL);
	if (!xdev->shadow_buf)
		return -ENOMEM;

	ret = xfz1986_urbs_alloc(xdev);
	if (ret)
		return ret;

	usb_set_intfdata(intf, xdev);

	dma_dev = usb_intf_get_dma_device(intf);
	if (dma_dev) {
		drm_dev_set_dma_dev(drm, dma_dev);
		put_device(dma_dev);
	}

	ret = drmm_mode_config_init(drm);
	if (ret)
		return ret;

	drm->mode_config.min_width = caps.width;
	drm->mode_config.max_width = caps.width;
	drm->mode_config.min_height = caps.height;
	drm->mode_config.max_height = caps.height;
	drm->mode_config.preferred_depth = 24;
	drm->mode_config.funcs = &xfz1986_mode_config_funcs;

	xfz1986_init_mode(xdev);

	ret = drm_universal_plane_init(drm, &xdev->plane, 0,
				       &xfz1986_plane_funcs,
				       xfz1986_plane_formats,
				       ARRAY_SIZE(xfz1986_plane_formats),
				       xfz1986_plane_modifiers,
				       DRM_PLANE_TYPE_PRIMARY, NULL);
	if (ret)
		return ret;

	drm_plane_helper_add(&xdev->plane, &xfz1986_plane_helper_funcs);
	drm_plane_enable_fb_damage_clips(&xdev->plane);

	ret = drm_crtc_init_with_planes(drm, &xdev->crtc, &xdev->plane, NULL,
					&xfz1986_crtc_funcs, NULL);
	if (ret)
		return ret;

	drm_crtc_helper_add(&xdev->crtc, &xfz1986_crtc_helper_funcs);

	xdev->encoder.possible_crtcs = drm_crtc_mask(&xdev->crtc);
	ret = drm_encoder_init(drm, &xdev->encoder, &xfz1986_encoder_funcs,
			       DRM_MODE_ENCODER_NONE, NULL);
	if (ret)
		return ret;

	drm_connector_helper_add(&xdev->connector,
				 &xfz1986_connector_helper_funcs);
	ret = drm_connector_init(drm, &xdev->connector,
				 &xfz1986_connector_funcs,
				 DRM_MODE_CONNECTOR_USB);
	if (ret)
		return ret;

	ret = drm_connector_attach_encoder(&xdev->connector, &xdev->encoder);
	if (ret)
		return ret;

	drm_mode_config_reset(drm);

	ret = drm_dev_register(drm, 0);
	if (ret)
		return ret;

	drm_client_setup(drm, NULL);

	dev_info(dev,
		 "xfz1986 display %ux%u enc=%u q=%u fps=%u max_frame=%zu urbs=%u\n",
		 caps.width, caps.height, caps.enc, caps.jpeg_quality,
		 caps.fps, xdev->max_frame_size, xdev->num_urbs);

	return 0;
}

static void xfz1986_disconnect(struct usb_interface *intf)
{
	struct xfz1986_device *xdev = usb_get_intfdata(intf);
	struct drm_device *drm = &xdev->drm;

	drm_dev_unplug(drm);
	drm_atomic_helper_shutdown(drm);
	cancel_delayed_work_sync(&xdev->work);
	usb_kill_anchored_urbs(&xdev->submitted);
	xfz1986_urbs_free(xdev);
}

static int xfz1986_suspend(struct usb_interface *intf, pm_message_t message)
{
	struct xfz1986_device *xdev = usb_get_intfdata(intf);
	int ret;

	ret = drm_mode_config_helper_suspend(&xdev->drm);
	cancel_delayed_work_sync(&xdev->work);
	usb_kill_anchored_urbs(&xdev->submitted);

	return ret;
}

static int xfz1986_resume(struct usb_interface *intf)
{
	struct xfz1986_device *xdev = usb_get_intfdata(intf);
	bool schedule = false;

	drm_mode_config_helper_resume(&xdev->drm);

	mutex_lock(&xdev->shadow_lock);
	if (xdev->display_enabled && xdev->shadow_buf) {
		xdev->shadow_dirty = true;
		schedule = true;
	}
	mutex_unlock(&xdev->shadow_lock);

	if (schedule)
		schedule_delayed_work(&xdev->work, 0);

	return 0;
}

static const struct usb_device_id xfz1986_id_table[] = {
	{ USB_DEVICE_INTERFACE_CLASS(0x303a, 0x2986, USB_CLASS_VENDOR_SPEC) },
	{ USB_DEVICE_INTERFACE_CLASS(0x303a, 0x2987, USB_CLASS_VENDOR_SPEC) },
	{ }
};
MODULE_DEVICE_TABLE(usb, xfz1986_id_table);

static struct usb_driver xfz1986_usb_driver = {
	.name		= "xfz1986",
	.probe		= xfz1986_probe,
	.disconnect	= xfz1986_disconnect,
	.suspend	= xfz1986_suspend,
	.resume		= xfz1986_resume,
	.reset_resume	= xfz1986_resume,
	.id_table	= xfz1986_id_table,
};
module_usb_driver(xfz1986_usb_driver);

MODULE_DESCRIPTION("xfz1986 v2.0 USB Display DRM driver");
MODULE_LICENSE("GPL");
