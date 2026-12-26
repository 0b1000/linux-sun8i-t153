// SPDX-License-Identifier: GPL-2.0
/*
 * Allwinner T153 (sun8i-t153) G2D200 V4L2 mem2mem driver
 */

#include <linux/align.h>
#include <linux/clk.h>
#include <linux/dma-mapping.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/jiffies.h>
#include <linux/minmax.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/reset.h>
#include <linux/slab.h>

#include <media/v4l2-ctrls.h>
#include <media/v4l2-device.h>
#include <media/v4l2-event.h>
#include <media/v4l2-ioctl.h>
#include <media/v4l2-mem2mem.h>

#include "sun8i-g2d.h"

static inline struct sun8i_g2d_ctx *sun8i_g2d_file2ctx(struct file *file)
{
	return container_of(file_to_v4l2_fh(file), struct sun8i_g2d_ctx, fh);
}

static void sun8i_g2d_finish_job(struct sun8i_g2d_dev *dev,
				 struct sun8i_g2d_ctx *ctx,
				 enum vb2_buffer_state state)
{
	struct vb2_v4l2_buffer *src_buf, *dst_buf;

	src_buf = v4l2_m2m_src_buf_remove(ctx->fh.m2m_ctx);
	dst_buf = v4l2_m2m_dst_buf_remove(ctx->fh.m2m_ctx);

	if (src_buf)
		v4l2_m2m_buf_done(src_buf, state);
	if (dst_buf)
		v4l2_m2m_buf_done(dst_buf, state);

	v4l2_m2m_job_finish(dev->m2m_dev, ctx->fh.m2m_ctx);
}

static void sun8i_g2d_timeout_work(struct work_struct *work)
{
	struct sun8i_g2d_dev *dev =
		container_of(work, struct sun8i_g2d_dev, timeout_work.work);
	void __iomem *ht = dev->base + G2D_HT_BASE(dev->thread_id);
	struct sun8i_g2d_ctx *ctx;
	unsigned long flags;
	u32 core_st, irq_st, to_info;

	spin_lock_irqsave(&dev->lock, flags);
	if (!dev->job_running || !dev->curr_ctx ||
	    time_before(jiffies, dev->job_deadline)) {
		spin_unlock_irqrestore(&dev->lock, flags);
		return;
	}

	core_st = readl(dev->base + G2D_TOP_BASE + G2D_TOP_CORE_ST);
	irq_st = readl(ht + G2D_HT_IRQ);
	to_info = readl(ht + G2D_HT_TO_INFO);

	writel(G2D_HT_IRQ_TASK_END | G2D_HT_IRQ_RCQ_ACCEPT | G2D_HT_IRQ_TIMEOUT,
	       ht + G2D_HT_IRQ);
	writel(0, ht + G2D_HT_IRQ_EN);
	sun8i_g2d_hw_reset_core(dev);

	ctx = dev->curr_ctx;
	dev->curr_ctx = NULL;
	dev->job_running = false;
	spin_unlock_irqrestore(&dev->lock, flags);

	dev_err(dev->dev,
		"job timeout: core_st=0x%08x irq=0x%08x to_info=0x%08x\n",
		core_st, irq_st, to_info);

	sun8i_g2d_finish_job(dev, ctx, VB2_BUF_STATE_ERROR);
}

static irqreturn_t sun8i_g2d_irq(int irq, void *data)
{
	struct sun8i_g2d_dev *dev = data;
	void __iomem *ht = dev->base + G2D_HT_BASE(dev->thread_id);
	enum vb2_buffer_state state;
	struct sun8i_g2d_ctx *ctx;
	unsigned long flags;
	u32 status;

	spin_lock_irqsave(&dev->lock, flags);
	status = readl(ht + G2D_HT_IRQ) &
		 (G2D_HT_IRQ_TASK_END | G2D_HT_IRQ_TIMEOUT);
	if (!status) {
		spin_unlock_irqrestore(&dev->lock, flags);
		return IRQ_NONE;
	}

	writel(status, ht + G2D_HT_IRQ);

	if (status & G2D_HT_IRQ_TIMEOUT) {
		sun8i_g2d_hw_reset_core(dev);
		state = VB2_BUF_STATE_ERROR;
	} else {
		sun8i_g2d_hw_reset_thread(dev);
		state = VB2_BUF_STATE_DONE;
	}

	ctx = dev->curr_ctx;
	dev->curr_ctx = NULL;
	dev->job_running = false;
	spin_unlock_irqrestore(&dev->lock, flags);

	if (status & G2D_HT_IRQ_TIMEOUT)
		dev_err(dev->dev, "hardware timeout IRQ (0x%08x)\n", status);

	if (ctx) {
		cancel_delayed_work(&dev->timeout_work);
		sun8i_g2d_finish_job(dev, ctx, state);
	}

	return IRQ_HANDLED;
}

static void sun8i_g2d_device_run(void *priv)
{
	struct sun8i_g2d_ctx *ctx = priv;
	struct sun8i_g2d_dev *dev = ctx->dev;
	struct vb2_v4l2_buffer *src_buf, *dst_buf;
	struct sun8i_g2d_job job;
	unsigned long flags;
	int ret;

	src_buf = v4l2_m2m_next_src_buf(ctx->fh.m2m_ctx);
	dst_buf = v4l2_m2m_next_dst_buf(ctx->fh.m2m_ctx);

	v4l2_m2m_buf_copy_metadata(src_buf, dst_buf);

	job.src_dma = vb2_dma_contig_plane_dma_addr(&src_buf->vb2_buf, 0);
	job.dst_dma = vb2_dma_contig_plane_dma_addr(&dst_buf->vb2_buf, 0);
	spin_lock_irqsave(&dev->lock, flags);
	job.src_pix = ctx->src_fmt;
	job.dst_pix = ctx->dst_fmt;
	job.src_crop = ctx->src_crop;
	job.dst_compose = ctx->dst_compose;
	job.rotate = ctx->rotate;
	job.hflip = ctx->hflip;
	job.vflip = ctx->vflip;
	job.bg_color = ctx->bg_color;
	spin_unlock_irqrestore(&dev->lock, flags);

	job.src_fmt = sun8i_g2d_find_format(job.src_pix.pixelformat);
	job.dst_fmt = sun8i_g2d_find_format(job.dst_pix.pixelformat);

	if (!job.src_fmt || !job.dst_fmt) {
		sun8i_g2d_finish_job(dev, ctx, VB2_BUF_STATE_ERROR);
		return;
	}

	if (job.rotate || job.hflip || job.vflip) {
		u32 exp_w = (job.rotate == 90 || job.rotate == 270) ?
			    job.src_crop.height : job.src_crop.width;
		u32 exp_h = (job.rotate == 90 || job.rotate == 270) ?
			    job.src_crop.width : job.src_crop.height;

		if (job.src_fmt->fourcc != job.dst_fmt->fourcc ||
		    exp_w != job.dst_compose.width ||
		    exp_h != job.dst_compose.height) {
			dev_warn_ratelimited(dev->dev,
					     "rotate path requires matching format and size\n");
			sun8i_g2d_finish_job(dev, ctx, VB2_BUF_STATE_ERROR);
			return;
		}
		ret = sun8i_g2d_build_rot_frame(&dev->rcq, &job);
	} else {
		ret = sun8i_g2d_build_mixer_frame(&dev->rcq, &job);
	}

	if (ret) {
		dev_warn_ratelimited(dev->dev, "failed to build RCQ frame: %d\n",
				     ret);
		sun8i_g2d_finish_job(dev, ctx, VB2_BUF_STATE_ERROR);
		return;
	}

	/* Ensure RCQ descriptors and register blocks are visible to DMA */
	wmb();

	spin_lock_irqsave(&dev->lock, flags);
	dev->curr_ctx = ctx;
	dev->job_running = true;
	dev->job_deadline = jiffies + msecs_to_jiffies(SUN8I_G2D_JOB_TIMEOUT_MS);
	sun8i_g2d_hw_submit(dev);
	mod_delayed_work(system_percpu_wq, &dev->timeout_work,
			 msecs_to_jiffies(SUN8I_G2D_JOB_TIMEOUT_MS));
	spin_unlock_irqrestore(&dev->lock, flags);
}

static void sun8i_g2d_sanitize_colorspace(struct v4l2_pix_format *pix,
					  const struct sun8i_g2d_fmt *fmt)
{
	switch (pix->colorspace) {
	case V4L2_COLORSPACE_SRGB:
	case V4L2_COLORSPACE_SMPTE170M:
	case V4L2_COLORSPACE_REC709:
		break;
	default:
		pix->colorspace = fmt->is_yuv ? V4L2_COLORSPACE_SMPTE170M :
						V4L2_COLORSPACE_SRGB;
		break;
	}

	if (pix->ycbcr_enc != V4L2_YCBCR_ENC_601 &&
	    pix->ycbcr_enc != V4L2_YCBCR_ENC_709)
		pix->ycbcr_enc = V4L2_MAP_YCBCR_ENC_DEFAULT(pix->colorspace);

	if (pix->quantization != V4L2_QUANTIZATION_FULL_RANGE &&
	    pix->quantization != V4L2_QUANTIZATION_LIM_RANGE)
		pix->quantization =
			V4L2_MAP_QUANTIZATION_DEFAULT(!fmt->is_yuv,
						      pix->colorspace,
						      pix->ycbcr_enc);

	pix->xfer_func = V4L2_MAP_XFER_FUNC_DEFAULT(pix->colorspace);
}

static void sun8i_g2d_prepare_format(struct v4l2_pix_format *pix)
{
	const struct sun8i_g2d_fmt *fmt;
	u32 align, min_bpl, max_bpl, bpl, sizeimage = 0;
	unsigned int i;

	fmt = sun8i_g2d_find_format(pix->pixelformat);
	if (!fmt) {
		fmt = sun8i_g2d_find_format(V4L2_PIX_FMT_ABGR32);
		pix->pixelformat = fmt->fourcc;
	}

	pix->width = clamp(pix->width, SUN8I_G2D_MIN_WIDTH,
			   SUN8I_G2D_MAX_WIDTH);
	pix->height = clamp(pix->height, SUN8I_G2D_MIN_HEIGHT,
			    SUN8I_G2D_MAX_HEIGHT);
	pix->width = ALIGN(pix->width, fmt->hsub);
	pix->height = ALIGN(pix->height, fmt->vsub);
	if (pix->width > SUN8I_G2D_MAX_WIDTH)
		pix->width = ALIGN_DOWN(SUN8I_G2D_MAX_WIDTH, fmt->hsub);
	if (pix->height > SUN8I_G2D_MAX_HEIGHT)
		pix->height = ALIGN_DOWN(SUN8I_G2D_MAX_HEIGHT, fmt->vsub);

	align = SUN8I_G2D_PITCH_ALIGN;
	if (fmt->planes > 1)
		align *= fmt->hsub / fmt->bpp[1];

	min_bpl = ALIGN(pix->width * fmt->bpp[0], align);
	max_bpl = ALIGN(SUN8I_G2D_MAX_WIDTH * fmt->bpp[0], align);
	bpl = ALIGN(clamp(pix->bytesperline, min_bpl, max_bpl), align);

	for (i = 0; i < fmt->planes; i++) {
		u32 p_size;

		if (i == 0)
			p_size = bpl * pix->height;
		else
			p_size = (bpl * fmt->bpp[i] / fmt->hsub) *
				 (pix->height / fmt->vsub);
		sizeimage += p_size;
	}

	pix->bytesperline = bpl;
	pix->sizeimage = sizeimage;
	pix->field = V4L2_FIELD_NONE;
	sun8i_g2d_sanitize_colorspace(pix, fmt);
}

static void sun8i_g2d_reset_rect(struct v4l2_rect *r,
				 const struct v4l2_pix_format *pix)
{
	r->left = 0;
	r->top = 0;
	r->width = pix->width;
	r->height = pix->height;
}

static int sun8i_g2d_querycap(struct file *file, void *priv,
			      struct v4l2_capability *cap)
{
	strscpy(cap->driver, SUN8I_G2D_NAME, sizeof(cap->driver));
	strscpy(cap->card, SUN8I_G2D_NAME, sizeof(cap->card));
	snprintf(cap->bus_info, sizeof(cap->bus_info),
		 "platform:%s", SUN8I_G2D_NAME);
	return 0;
}

static int sun8i_g2d_enum_fmt_vid_cap(struct file *file, void *priv,
				      struct v4l2_fmtdesc *f)
{
	return sun8i_g2d_enum_fmt(f, true);
}

static int sun8i_g2d_enum_fmt_vid_out(struct file *file, void *priv,
				      struct v4l2_fmtdesc *f)
{
	return sun8i_g2d_enum_fmt(f, false);
}

static int sun8i_g2d_enum_framesizes(struct file *file, void *priv,
				     struct v4l2_frmsizeenum *fsize)
{
	const struct sun8i_g2d_fmt *fmt;

	if (fsize->index != 0)
		return -EINVAL;

	fmt = sun8i_g2d_find_format(fsize->pixel_format);
	if (!fmt)
		return -EINVAL;

	fsize->type = V4L2_FRMSIZE_TYPE_STEPWISE;
	fsize->stepwise.min_width = SUN8I_G2D_MIN_WIDTH;
	fsize->stepwise.min_height = SUN8I_G2D_MIN_HEIGHT;
	fsize->stepwise.max_width = SUN8I_G2D_MAX_WIDTH;
	fsize->stepwise.max_height = SUN8I_G2D_MAX_HEIGHT;
	fsize->stepwise.step_width = fmt->hsub;
	fsize->stepwise.step_height = fmt->vsub;
	return 0;
}

static int sun8i_g2d_g_fmt_vid_cap(struct file *file, void *priv,
				   struct v4l2_format *f)
{
	struct sun8i_g2d_ctx *ctx = sun8i_g2d_file2ctx(file);

	f->fmt.pix = ctx->dst_fmt;
	return 0;
}

static int sun8i_g2d_g_fmt_vid_out(struct file *file, void *priv,
				   struct v4l2_format *f)
{
	struct sun8i_g2d_ctx *ctx = sun8i_g2d_file2ctx(file);

	f->fmt.pix = ctx->src_fmt;
	return 0;
}

static int sun8i_g2d_try_fmt_vid_cap(struct file *file, void *priv,
				     struct v4l2_format *f)
{
	struct sun8i_g2d_ctx *ctx = sun8i_g2d_file2ctx(file);
	struct v4l2_pix_format *pix = &f->fmt.pix;
	bool set_csc = pix->flags & V4L2_PIX_FMT_FLAG_SET_CSC;

	if (!set_csc) {
		const struct sun8i_g2d_fmt *src_fmt =
			sun8i_g2d_find_format(ctx->src_fmt.pixelformat);
		const struct sun8i_g2d_fmt *dst_fmt =
			sun8i_g2d_find_format(pix->pixelformat);

		if (!dst_fmt)
			dst_fmt = sun8i_g2d_find_format(V4L2_PIX_FMT_ABGR32);

		pix->colorspace = ctx->src_fmt.colorspace;
		pix->ycbcr_enc = ctx->src_fmt.ycbcr_enc;
		pix->xfer_func = ctx->src_fmt.xfer_func;
		if (src_fmt && dst_fmt && src_fmt->is_yuv == dst_fmt->is_yuv)
			pix->quantization = ctx->src_fmt.quantization;
		else
			pix->quantization = V4L2_QUANTIZATION_DEFAULT;
	}
	pix->flags &= ~V4L2_PIX_FMT_FLAG_SET_CSC;
	sun8i_g2d_prepare_format(pix);
	return 0;
}

static int sun8i_g2d_try_fmt_vid_out(struct file *file, void *priv,
				     struct v4l2_format *f)
{
	struct v4l2_pix_format *pix = &f->fmt.pix;

	pix->flags &= ~V4L2_PIX_FMT_FLAG_SET_CSC;
	sun8i_g2d_prepare_format(pix);
	return 0;
}

static int sun8i_g2d_s_fmt_vid_cap(struct file *file, void *priv,
				   struct v4l2_format *f)
{
	struct sun8i_g2d_ctx *ctx = sun8i_g2d_file2ctx(file);
	struct vb2_queue *vq;
	int ret;

	vq = v4l2_m2m_get_vq(ctx->fh.m2m_ctx, f->type);
	if (vb2_is_busy(vq))
		return -EBUSY;

	ret = sun8i_g2d_try_fmt_vid_cap(file, priv, f);
	if (ret)
		return ret;

	ctx->dst_fmt = f->fmt.pix;
	sun8i_g2d_reset_rect(&ctx->dst_compose, &ctx->dst_fmt);
	return 0;
}

static int sun8i_g2d_s_fmt_vid_out(struct file *file, void *priv,
				   struct v4l2_format *f)
{
	struct sun8i_g2d_ctx *ctx = sun8i_g2d_file2ctx(file);
	struct vb2_queue *vq;
	int ret;

	vq = v4l2_m2m_get_vq(ctx->fh.m2m_ctx, f->type);
	if (vb2_is_busy(vq))
		return -EBUSY;

	ret = sun8i_g2d_try_fmt_vid_out(file, priv, f);
	if (ret)
		return ret;

	ctx->src_fmt = f->fmt.pix;
	sun8i_g2d_reset_rect(&ctx->src_crop, &ctx->src_fmt);
	return 0;
}

static int sun8i_g2d_g_selection(struct file *file, void *priv,
				 struct v4l2_selection *s)
{
	struct sun8i_g2d_ctx *ctx = sun8i_g2d_file2ctx(file);

	if (s->type == V4L2_BUF_TYPE_VIDEO_OUTPUT) {
		switch (s->target) {
		case V4L2_SEL_TGT_CROP:
			s->r = ctx->src_crop;
			return 0;
		case V4L2_SEL_TGT_CROP_DEFAULT:
		case V4L2_SEL_TGT_CROP_BOUNDS:
			sun8i_g2d_reset_rect(&s->r, &ctx->src_fmt);
			return 0;
		default:
			return -EINVAL;
		}
	}

	if (s->type == V4L2_BUF_TYPE_VIDEO_CAPTURE) {
		switch (s->target) {
		case V4L2_SEL_TGT_COMPOSE:
			s->r = ctx->dst_compose;
			return 0;
		case V4L2_SEL_TGT_COMPOSE_DEFAULT:
		case V4L2_SEL_TGT_COMPOSE_BOUNDS:
			sun8i_g2d_reset_rect(&s->r, &ctx->dst_fmt);
			return 0;
		default:
			return -EINVAL;
		}
	}

	return -EINVAL;
}

static u32 sun8i_g2d_crop_left_align(const struct sun8i_g2d_fmt *fmt)
{
	if (fmt->planes == 3 && fmt->hsub == 2 && fmt->bpp[1] == 1)
		return 8;
	if (fmt->planes == 2 && fmt->hsub == 2 && fmt->bpp[0] == 1)
		return 4;
	if (fmt->planes == 1 && fmt->bpp[0] == 3)
		return 4;
	if (fmt->planes == 1 && fmt->bpp[0] == 2 && fmt->hsub == 1)
		return 2;
	return fmt->hsub;
}

static int sun8i_g2d_s_selection(struct file *file, void *priv,
				 struct v4l2_selection *s)
{
	struct sun8i_g2d_ctx *ctx = sun8i_g2d_file2ctx(file);
	const struct v4l2_pix_format *pix;
	const struct sun8i_g2d_fmt *fmt;
	struct v4l2_rect r = s->r;
	unsigned long flags;
	u32 left_align;

	if (s->type == V4L2_BUF_TYPE_VIDEO_OUTPUT &&
	    s->target == V4L2_SEL_TGT_CROP) {
		pix = &ctx->src_fmt;
	} else if (s->type == V4L2_BUF_TYPE_VIDEO_CAPTURE &&
		   s->target == V4L2_SEL_TGT_COMPOSE) {
		pix = &ctx->dst_fmt;
	} else {
		return -EINVAL;
	}

	fmt = sun8i_g2d_find_format(pix->pixelformat);
	if (!fmt)
		return -EINVAL;

	left_align = (s->target == V4L2_SEL_TGT_CROP ||
		      ctx->rotate || ctx->hflip || ctx->vflip) ?
		     sun8i_g2d_crop_left_align(fmt) : fmt->hsub;

	r.left = ALIGN_DOWN(clamp_t(s32, r.left, 0,
				    pix->width - SUN8I_G2D_MIN_WIDTH),
			    left_align);
	r.top = ALIGN_DOWN(clamp_t(s32, r.top, 0,
				   pix->height - SUN8I_G2D_MIN_HEIGHT),
			   fmt->vsub);
	r.width = ALIGN_DOWN(clamp(r.width, SUN8I_G2D_MIN_WIDTH,
				   pix->width - r.left),
			     fmt->hsub);
	r.height = ALIGN_DOWN(clamp(r.height, SUN8I_G2D_MIN_HEIGHT,
				    pix->height - r.top),
			      fmt->vsub);

	if (r.width < SUN8I_G2D_MIN_WIDTH || r.height < SUN8I_G2D_MIN_HEIGHT)
		return -EINVAL;

	spin_lock_irqsave(&ctx->dev->lock, flags);
	if (s->type == V4L2_BUF_TYPE_VIDEO_OUTPUT)
		ctx->src_crop = r;
	else
		ctx->dst_compose = r;
	spin_unlock_irqrestore(&ctx->dev->lock, flags);

	s->r = r;
	return 0;
}

static const struct v4l2_ioctl_ops sun8i_g2d_ioctl_ops = {
	.vidioc_querycap		= sun8i_g2d_querycap,
	.vidioc_enum_framesizes		= sun8i_g2d_enum_framesizes,

	.vidioc_enum_fmt_vid_cap	= sun8i_g2d_enum_fmt_vid_cap,
	.vidioc_g_fmt_vid_cap		= sun8i_g2d_g_fmt_vid_cap,
	.vidioc_try_fmt_vid_cap		= sun8i_g2d_try_fmt_vid_cap,
	.vidioc_s_fmt_vid_cap		= sun8i_g2d_s_fmt_vid_cap,

	.vidioc_enum_fmt_vid_out	= sun8i_g2d_enum_fmt_vid_out,
	.vidioc_g_fmt_vid_out		= sun8i_g2d_g_fmt_vid_out,
	.vidioc_try_fmt_vid_out		= sun8i_g2d_try_fmt_vid_out,
	.vidioc_s_fmt_vid_out		= sun8i_g2d_s_fmt_vid_out,

	.vidioc_g_selection		= sun8i_g2d_g_selection,
	.vidioc_s_selection		= sun8i_g2d_s_selection,

	.vidioc_reqbufs			= v4l2_m2m_ioctl_reqbufs,
	.vidioc_querybuf		= v4l2_m2m_ioctl_querybuf,
	.vidioc_qbuf			= v4l2_m2m_ioctl_qbuf,
	.vidioc_dqbuf			= v4l2_m2m_ioctl_dqbuf,
	.vidioc_prepare_buf		= v4l2_m2m_ioctl_prepare_buf,
	.vidioc_create_bufs		= v4l2_m2m_ioctl_create_bufs,
	.vidioc_expbuf			= v4l2_m2m_ioctl_expbuf,

	.vidioc_streamon		= v4l2_m2m_ioctl_streamon,
	.vidioc_streamoff		= v4l2_m2m_ioctl_streamoff,

	.vidioc_log_status		= v4l2_ctrl_log_status,
	.vidioc_subscribe_event		= v4l2_ctrl_subscribe_event,
	.vidioc_unsubscribe_event	= v4l2_event_unsubscribe,
};

static int sun8i_g2d_queue_setup(struct vb2_queue *vq, unsigned int *nbuffers,
				 unsigned int *nplanes, unsigned int sizes[],
				 struct device *alloc_devs[])
{
	struct sun8i_g2d_ctx *ctx = vb2_get_drv_priv(vq);
	const struct v4l2_pix_format *pix =
		V4L2_TYPE_IS_OUTPUT(vq->type) ? &ctx->src_fmt : &ctx->dst_fmt;

	if (*nplanes) {
		if (*nplanes != 1 || sizes[0] < pix->sizeimage)
			return -EINVAL;
		return 0;
	}

	*nplanes = 1;
	sizes[0] = pix->sizeimage;
	return 0;
}

static int sun8i_g2d_buf_prepare(struct vb2_buffer *vb)
{
	struct sun8i_g2d_ctx *ctx = vb2_get_drv_priv(vb->vb2_queue);
	const struct v4l2_pix_format *pix =
		V4L2_TYPE_IS_OUTPUT(vb->vb2_queue->type) ?
		&ctx->src_fmt : &ctx->dst_fmt;

	if (vb2_plane_size(vb, 0) < pix->sizeimage)
		return -EINVAL;

	vb2_set_plane_payload(vb, 0, pix->sizeimage);
	return 0;
}

static void sun8i_g2d_buf_queue(struct vb2_buffer *vb)
{
	struct sun8i_g2d_ctx *ctx = vb2_get_drv_priv(vb->vb2_queue);

	v4l2_m2m_buf_queue(ctx->fh.m2m_ctx, to_vb2_v4l2_buffer(vb));
}

static void sun8i_g2d_queue_cleanup(struct vb2_queue *vq, u32 state)
{
	struct sun8i_g2d_ctx *ctx = vb2_get_drv_priv(vq);
	struct vb2_v4l2_buffer *vbuf;

	for (;;) {
		if (V4L2_TYPE_IS_OUTPUT(vq->type))
			vbuf = v4l2_m2m_src_buf_remove(ctx->fh.m2m_ctx);
		else
			vbuf = v4l2_m2m_dst_buf_remove(ctx->fh.m2m_ctx);
		if (!vbuf)
			break;
		v4l2_m2m_buf_done(vbuf, state);
	}
}

static int sun8i_g2d_start_streaming(struct vb2_queue *vq, unsigned int count)
{
	struct sun8i_g2d_ctx *ctx = vb2_get_drv_priv(vq);
	int ret;

	if (!V4L2_TYPE_IS_OUTPUT(vq->type))
		return 0;

	ret = pm_runtime_resume_and_get(ctx->dev->dev);
	if (ret < 0) {
		sun8i_g2d_queue_cleanup(vq, VB2_BUF_STATE_QUEUED);
		return ret;
	}

	return 0;
}

static void sun8i_g2d_stop_streaming(struct vb2_queue *vq)
{
	struct sun8i_g2d_ctx *ctx = vb2_get_drv_priv(vq);

	if (V4L2_TYPE_IS_OUTPUT(vq->type))
		pm_runtime_put(ctx->dev->dev);

	sun8i_g2d_queue_cleanup(vq, VB2_BUF_STATE_ERROR);
}

static const struct vb2_ops sun8i_g2d_qops = {
	.queue_setup		= sun8i_g2d_queue_setup,
	.buf_prepare		= sun8i_g2d_buf_prepare,
	.buf_queue		= sun8i_g2d_buf_queue,
	.start_streaming	= sun8i_g2d_start_streaming,
	.stop_streaming		= sun8i_g2d_stop_streaming,
};

static int sun8i_g2d_queue_init(void *priv, struct vb2_queue *src_vq,
				struct vb2_queue *dst_vq)
{
	struct sun8i_g2d_ctx *ctx = priv;
	int ret;

	src_vq->type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
	src_vq->io_modes = VB2_MMAP | VB2_DMABUF;
	src_vq->drv_priv = ctx;
	src_vq->buf_struct_size = sizeof(struct v4l2_m2m_buffer);
	src_vq->min_queued_buffers = 1;
	src_vq->ops = &sun8i_g2d_qops;
	src_vq->mem_ops = &vb2_dma_contig_memops;
	src_vq->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_COPY;
	src_vq->lock = &ctx->dev->dev_mutex;
	src_vq->dev = ctx->dev->dev;

	ret = vb2_queue_init(src_vq);
	if (ret)
		return ret;

	dst_vq->type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	dst_vq->io_modes = VB2_MMAP | VB2_DMABUF;
	dst_vq->drv_priv = ctx;
	dst_vq->buf_struct_size = sizeof(struct v4l2_m2m_buffer);
	dst_vq->min_queued_buffers = 1;
	dst_vq->ops = &sun8i_g2d_qops;
	dst_vq->mem_ops = &vb2_dma_contig_memops;
	dst_vq->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_COPY;
	dst_vq->lock = &ctx->dev->dev_mutex;
	dst_vq->dev = ctx->dev->dev;

	return vb2_queue_init(dst_vq);
}

static bool sun8i_g2d_ctx_streaming(struct sun8i_g2d_ctx *ctx)
{
	struct vb2_queue *src_vq = v4l2_m2m_get_vq(ctx->fh.m2m_ctx,
						   V4L2_BUF_TYPE_VIDEO_OUTPUT);
	struct vb2_queue *dst_vq = v4l2_m2m_get_vq(ctx->fh.m2m_ctx,
						   V4L2_BUF_TYPE_VIDEO_CAPTURE);

	return vb2_is_streaming(src_vq) || vb2_is_streaming(dst_vq);
}

static int sun8i_g2d_s_ctrl(struct v4l2_ctrl *ctrl)
{
	struct sun8i_g2d_ctx *ctx =
		container_of(ctrl->handler, struct sun8i_g2d_ctx, ctrl_handler);
	unsigned long flags;

	switch (ctrl->id) {
	case V4L2_CID_ROTATE:
		if (sun8i_g2d_ctx_streaming(ctx))
			return -EBUSY;
		ctx->rotate = ctrl->val;
		return 0;
	case V4L2_CID_HFLIP:
		if (sun8i_g2d_ctx_streaming(ctx))
			return -EBUSY;
		ctx->hflip = !!ctrl->val;
		return 0;
	case V4L2_CID_VFLIP:
		if (sun8i_g2d_ctx_streaming(ctx))
			return -EBUSY;
		ctx->vflip = !!ctrl->val;
		return 0;
	case V4L2_CID_BG_COLOR:
		spin_lock_irqsave(&ctx->dev->lock, flags);
		ctx->bg_color = 0xff000000U | (ctrl->val & 0x00ffffffU);
		spin_unlock_irqrestore(&ctx->dev->lock, flags);
		return 0;
	default:
		return -EINVAL;
	}
}

static const struct v4l2_ctrl_ops sun8i_g2d_ctrl_ops = {
	.s_ctrl = sun8i_g2d_s_ctrl,
};

static int sun8i_g2d_setup_ctrls(struct sun8i_g2d_ctx *ctx)
{
	int ret;

	v4l2_ctrl_handler_init(&ctx->ctrl_handler, 4);

	v4l2_ctrl_new_std(&ctx->ctrl_handler, &sun8i_g2d_ctrl_ops,
			  V4L2_CID_ROTATE, 0, 270, 90, 0);
	v4l2_ctrl_new_std(&ctx->ctrl_handler, &sun8i_g2d_ctrl_ops,
			  V4L2_CID_HFLIP, 0, 1, 1, 0);
	v4l2_ctrl_new_std(&ctx->ctrl_handler, &sun8i_g2d_ctrl_ops,
			  V4L2_CID_VFLIP, 0, 1, 1, 0);
	v4l2_ctrl_new_std(&ctx->ctrl_handler, &sun8i_g2d_ctrl_ops,
			  V4L2_CID_BG_COLOR, 0, 0x00ffffff, 1, 0);

	if (ctx->ctrl_handler.error) {
		ret = ctx->ctrl_handler.error;
		v4l2_ctrl_handler_free(&ctx->ctrl_handler);
		return ret;
	}

	ret = v4l2_ctrl_handler_setup(&ctx->ctrl_handler);
	if (ret)
		v4l2_ctrl_handler_free(&ctx->ctrl_handler);

	return ret;
}

static int sun8i_g2d_open(struct file *file)
{
	struct sun8i_g2d_dev *dev = video_drvdata(file);
	struct sun8i_g2d_ctx *ctx;
	int ret;

	if (mutex_lock_interruptible(&dev->dev_mutex))
		return -ERESTARTSYS;

	ctx = kzalloc_obj(*ctx);
	if (!ctx) {
		ret = -ENOMEM;
		goto err_unlock;
	}

	ctx->dev = dev;
	ctx->bg_color = 0xff000000U;

	ctx->src_fmt.pixelformat = V4L2_PIX_FMT_ABGR32;
	ctx->src_fmt.width = 640;
	ctx->src_fmt.height = 480;
	sun8i_g2d_prepare_format(&ctx->src_fmt);
	sun8i_g2d_reset_rect(&ctx->src_crop, &ctx->src_fmt);

	ctx->dst_fmt = ctx->src_fmt;
	sun8i_g2d_reset_rect(&ctx->dst_compose, &ctx->dst_fmt);

	v4l2_fh_init(&ctx->fh, video_devdata(file));
	ctx->fh.m2m_ctx = v4l2_m2m_ctx_init(dev->m2m_dev, ctx,
					    sun8i_g2d_queue_init);
	if (IS_ERR(ctx->fh.m2m_ctx)) {
		ret = PTR_ERR(ctx->fh.m2m_ctx);
		goto err_free;
	}

	ret = sun8i_g2d_setup_ctrls(ctx);
	if (ret)
		goto err_m2m_release;

	ctx->fh.ctrl_handler = &ctx->ctrl_handler;
	v4l2_fh_add(&ctx->fh, file);

	mutex_unlock(&dev->dev_mutex);
	return 0;

err_m2m_release:
	v4l2_m2m_ctx_release(ctx->fh.m2m_ctx);
err_free:
	v4l2_fh_exit(&ctx->fh);
	kfree(ctx);
err_unlock:
	mutex_unlock(&dev->dev_mutex);
	return ret;
}

static int sun8i_g2d_release(struct file *file)
{
	struct sun8i_g2d_dev *dev = video_drvdata(file);
	struct sun8i_g2d_ctx *ctx = sun8i_g2d_file2ctx(file);

	mutex_lock(&dev->dev_mutex);
	v4l2_fh_del(&ctx->fh, file);
	v4l2_fh_exit(&ctx->fh);
	v4l2_m2m_ctx_release(ctx->fh.m2m_ctx);
	v4l2_ctrl_handler_free(&ctx->ctrl_handler);
	kfree(ctx);
	mutex_unlock(&dev->dev_mutex);

	return 0;
}

static const struct v4l2_file_operations sun8i_g2d_fops = {
	.owner		= THIS_MODULE,
	.open		= sun8i_g2d_open,
	.release	= sun8i_g2d_release,
	.poll		= v4l2_m2m_fop_poll,
	.unlocked_ioctl	= video_ioctl2,
	.mmap		= v4l2_m2m_fop_mmap,
};

static const struct video_device sun8i_g2d_video_device = {
	.name		= SUN8I_G2D_NAME,
	.vfl_dir	= VFL_DIR_M2M,
	.fops		= &sun8i_g2d_fops,
	.ioctl_ops	= &sun8i_g2d_ioctl_ops,
	.minor		= -1,
	.release	= video_device_release_empty,
	.device_caps	= V4L2_CAP_VIDEO_M2M | V4L2_CAP_STREAMING,
};

static const struct v4l2_m2m_ops sun8i_g2d_m2m_ops = {
	.device_run	= sun8i_g2d_device_run,
};

static int sun8i_g2d_runtime_resume(struct device *device)
{
	struct sun8i_g2d_dev *dev = dev_get_drvdata(device);
	int ret;

	ret = reset_control_deassert(dev->vo_rst);
	if (ret) {
		dev_err(dev->dev, "failed to deassert vo reset: %d\n", ret);
		return ret;
	}

	ret = reset_control_deassert(dev->g2d_rst);
	if (ret) {
		dev_err(dev->dev, "failed to deassert g2d reset: %d\n", ret);
		goto err_vo_rst;
	}

	ret = clk_prepare_enable(dev->bus_clk);
	if (ret) {
		dev_err(dev->dev, "failed to enable bus clock: %d\n", ret);
		goto err_g2d_rst;
	}

	ret = clk_prepare_enable(dev->mod_clk);
	if (ret) {
		dev_err(dev->dev, "failed to enable mod clock: %d\n", ret);
		goto err_bus_clk;
	}

	sun8i_g2d_hw_enable(dev);
	return 0;

err_bus_clk:
	clk_disable_unprepare(dev->bus_clk);
err_g2d_rst:
	reset_control_assert(dev->g2d_rst);
err_vo_rst:
	reset_control_assert(dev->vo_rst);
	return ret;
}

static int sun8i_g2d_runtime_suspend(struct device *device)
{
	struct sun8i_g2d_dev *dev = dev_get_drvdata(device);

	WARN_ON(READ_ONCE(dev->job_running));

	/* Clear top/thread IRQ and clock gates before disabling clocks */
	sun8i_g2d_hw_disable(dev);
	clk_disable_unprepare(dev->mod_clk);
	clk_disable_unprepare(dev->bus_clk);
	reset_control_assert(dev->g2d_rst);
	reset_control_assert(dev->vo_rst);

	return 0;
}

static int sun8i_g2d_probe(struct platform_device *pdev)
{
	struct sun8i_g2d_dev *dev;
	struct video_device *vfd;
	u32 ver_ctl, ver_tim;
	int ret;

	dev = devm_kzalloc(&pdev->dev, sizeof(*dev), GFP_KERNEL);
	if (!dev)
		return -ENOMEM;

	dev->dev = &pdev->dev;
	dev->thread_id = 0;
	mutex_init(&dev->dev_mutex);
	spin_lock_init(&dev->lock);
	INIT_DELAYED_WORK(&dev->timeout_work, sun8i_g2d_timeout_work);

	ret = dma_set_mask_and_coherent(dev->dev, DMA_BIT_MASK(40));
	if (ret)
		return dev_err_probe(dev->dev, ret,
				     "failed to set 40-bit DMA mask\n");

	dev->base = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(dev->base))
		return PTR_ERR(dev->base);

	dev->irq = platform_get_irq(pdev, 0);
	if (dev->irq < 0)
		return dev->irq;

	dev->bus_clk = devm_clk_get(dev->dev, "bus");
	if (IS_ERR(dev->bus_clk))
		return dev_err_probe(dev->dev, PTR_ERR(dev->bus_clk),
				     "failed to get bus clock\n");

	dev->mod_clk = devm_clk_get(dev->dev, "mod");
	if (IS_ERR(dev->mod_clk))
		return dev_err_probe(dev->dev, PTR_ERR(dev->mod_clk),
				     "failed to get mod clock\n");

	dev->g2d_rst = devm_reset_control_get_exclusive(dev->dev, "g2d");
	if (IS_ERR(dev->g2d_rst))
		return dev_err_probe(dev->dev, PTR_ERR(dev->g2d_rst),
				     "failed to get g2d reset\n");

	dev->vo_rst = devm_reset_control_get_shared(dev->dev, "vo");
	if (IS_ERR(dev->vo_rst))
		return dev_err_probe(dev->dev, PTR_ERR(dev->vo_rst),
				     "failed to get shared vo reset\n");

	dev->rcq.size = G2D_RCQ_SLOT_SIZE;
	dev->rcq.vaddr = dmam_alloc_coherent(dev->dev, dev->rcq.size,
					     &dev->rcq.paddr, GFP_KERNEL);
	if (!dev->rcq.vaddr)
		return -ENOMEM;

	ret = devm_request_irq(dev->dev, dev->irq, sun8i_g2d_irq,
			       IRQF_NO_AUTOEN, dev_name(dev->dev), dev);
	if (ret)
		return dev_err_probe(dev->dev, ret, "failed to request IRQ\n");

	platform_set_drvdata(pdev, dev);
	pm_runtime_enable(dev->dev);

	ret = pm_runtime_resume_and_get(dev->dev);
	if (ret < 0)
		goto err_pm_disable;

	writel(G2D_HT_IRQ_TASK_END | G2D_HT_IRQ_RCQ_ACCEPT | G2D_HT_IRQ_TIMEOUT,
	       dev->base + G2D_HT_BASE(dev->thread_id) + G2D_HT_IRQ);
	writel(0, dev->base + G2D_HT_BASE(dev->thread_id) + G2D_HT_IRQ_EN);

	ver_ctl = readl(dev->base + G2D_TOP_BASE + G2D_TOP_VER_CTL);
	ver_tim = readl(dev->base + G2D_TOP_BASE + G2D_TOP_VER_TIM);
	pm_runtime_put_sync(dev->dev);

	enable_irq(dev->irq);

	ret = v4l2_device_register(dev->dev, &dev->v4l2_dev);
	if (ret)
		goto err_disable_irq;

	dev->m2m_dev = v4l2_m2m_init(&sun8i_g2d_m2m_ops);
	if (IS_ERR(dev->m2m_dev)) {
		ret = PTR_ERR(dev->m2m_dev);
		goto err_v4l2;
	}

	dev->vfd = sun8i_g2d_video_device;
	vfd = &dev->vfd;
	vfd->lock = &dev->dev_mutex;
	vfd->v4l2_dev = &dev->v4l2_dev;
	video_set_drvdata(vfd, dev);

	ret = video_register_device(vfd, VFL_TYPE_VIDEO, -1);
	if (ret)
		goto err_m2m;

	v4l2_info(&dev->v4l2_dev,
		  "G2D200 ver_ctl=0x%08x ver_tim=0x%08x registered as /dev/video%d\n",
		  ver_ctl, ver_tim, vfd->num);
	return 0;

err_m2m:
	v4l2_m2m_release(dev->m2m_dev);
err_v4l2:
	v4l2_device_unregister(&dev->v4l2_dev);
err_disable_irq:
	disable_irq(dev->irq);
err_pm_disable:
	pm_runtime_disable(dev->dev);
	return ret;
}

static void sun8i_g2d_remove(struct platform_device *pdev)
{
	struct sun8i_g2d_dev *dev = platform_get_drvdata(pdev);

	video_unregister_device(&dev->vfd);
	disable_irq(dev->irq);
	cancel_delayed_work_sync(&dev->timeout_work);
	v4l2_m2m_release(dev->m2m_dev);
	v4l2_device_unregister(&dev->v4l2_dev);
	pm_runtime_disable(&pdev->dev);
	if (!pm_runtime_status_suspended(&pdev->dev)) {
		sun8i_g2d_runtime_suspend(&pdev->dev);
		pm_runtime_set_suspended(&pdev->dev);
	}
}

static const struct of_device_id sun8i_g2d_dt_match[] = {
	{ .compatible = "allwinner,sun8i-t153-g2d" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, sun8i_g2d_dt_match);

static const struct dev_pm_ops sun8i_g2d_pm_ops = {
	RUNTIME_PM_OPS(sun8i_g2d_runtime_suspend, sun8i_g2d_runtime_resume,
		       NULL)
};

static struct platform_driver sun8i_g2d_driver = {
	.probe	= sun8i_g2d_probe,
	.remove	= sun8i_g2d_remove,
	.driver	= {
		.name		= SUN8I_G2D_NAME,
		.of_match_table	= sun8i_g2d_dt_match,
		.pm		= pm_ptr(&sun8i_g2d_pm_ops),
	},
};
module_platform_driver(sun8i_g2d_driver);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Allwinner T153 mainline contributors");
MODULE_DESCRIPTION("Allwinner T153 G2D200 V4L2 mem2mem driver");
