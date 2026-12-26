// SPDX-License-Identifier: GPL-2.0-only
/*
 * Virtual Allwinner Cedrus V4L2 stateless H.264 M2M decoder driver for
 * Passport QEMU simulator.
 *
 * Exposes /dev/video0 + /dev/media0 with driver="cedrus", matching the exact
 * Linux 5.4 Request API and h264-ctrls.h ABI expected by epass_drm_app's
 * src/vdec/vdec_v4l2.c (OUTPUT=H264_SLICE 'S264', CAPTURE='ST12' NV12
 * exported via VIDIOC_EXPBUF dma-buf and imported into passport_sim_drm.ko).
 *
 * Session isolation:
 *   - Monotonic session_id emitted via SIM_VDEC_MSG_RESET on open/stop/release.
 *   - Capture DMA-contig buffers initialized to limited-range black (Y=16, UV=128)
 *     instead of zeros (Y=0, UV=0 = solid green).
 *   - Incoming SIM_VDEC_MSG_FRAME writes are accepted strictly for the active
 *     in-flight (session_id, cap_slot) so stale/previous-video frames can never
 *     flash back or tear a buffer currently scanned out by DRM.
 */
#include <linux/dma-mapping.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/poll.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/wait.h>
#include <linux/workqueue.h>

#include <media/h264-ctrls.h>
#include <media/media-device.h>
#include <media/v4l2-ctrls.h>
#include <media/v4l2-dev.h>
#include <media/v4l2-device.h>
#include <media/v4l2-event.h>
#include <media/v4l2-ioctl.h>
#include <media/v4l2-mem2mem.h>
#include <media/videobuf2-dma-contig.h>

#ifndef V4L2_PIX_FMT_SUNXI_TILED_NV12
#define V4L2_PIX_FMT_SUNXI_TILED_NV12 v4l2_fourcc('S', 'T', '1', '2')
#endif

#define SIM_VDEC_NAME       "cedrus"
#define SIM_VDEC_MAX_SLOTS  32
#define SIM_VDEC_MAX_NAL    (1024 * 1024)
#define SIM_VDEC_MAX_FRAME  (2048 * 2048 * 2)
#define SIM_VDEC_RESET_CAP  8

#define SIM_VDEC_MSG_REQ    1u
#define SIM_VDEC_MSG_FRAME  2u
#define SIM_VDEC_MSG_DONE   3u
#define SIM_VDEC_MSG_RESET  4u

struct sim_vdec_req_hdr {
	u32 msg_type;       /* SIM_VDEC_MSG_REQ */
	u32 session_id;
	u32 seq;
	u32 cap_slot;
	u32 coded_w;
	u32 coded_h;
	u32 bpl;
	u32 align_h;
	u64 ts_ns;
	u32 nal_size;
	u32 ctrl_blob_size;
} __packed;

struct sim_vdec_ctrl_blob {
	struct v4l2_ctrl_h264_sps sps;
	struct v4l2_ctrl_h264_pps pps;
	struct v4l2_ctrl_h264_scaling_matrix sm;
	struct v4l2_ctrl_h264_slice_params slice;
	struct v4l2_ctrl_h264_decode_params dec;
};

struct sim_vdec_reply_hdr {
	u32 msg_type;       /* SIM_VDEC_MSG_FRAME or SIM_VDEC_MSG_DONE */
	u32 session_id;
	u32 seq_or_slot;    /* seq for DONE, cap_slot for FRAME */
	u32 status_or_w;    /* status for DONE, width for FRAME */
	u32 h;
	u32 bpl;
	u32 data_len;       /* linear NV12 bytes following header for FRAME */
} __packed;

struct sim_vdec_reset_pkt {
	u32 msg_type;       /* SIM_VDEC_MSG_RESET */
	u32 session_id;
} __packed;

struct sim_vdec_ctx {
	struct v4l2_fh fh;
	struct sim_vdec_dev *dev;
	struct mutex lock;
	struct v4l2_ctrl_handler hdl;
	struct v4l2_pix_format src_fmt;
	struct v4l2_pix_format dst_fmt;

	struct v4l2_ctrl *c_sps;
	struct v4l2_ctrl *c_pps;
	struct v4l2_ctrl *c_sm;
	struct v4l2_ctrl *c_slice;
	struct v4l2_ctrl *c_dec;

	u32 session_id;
	bool had_run;

	void *cap_vaddr[SIM_VDEC_MAX_SLOTS];
	size_t cap_size[SIM_VDEC_MAX_SLOTS];
	bool slot_owned[SIM_VDEC_MAX_SLOTS];
};

struct sim_vdec_dev {
	struct platform_device *pdev;
	struct v4l2_device v4l2_dev;
	struct video_device vfd;
	struct media_device mdev;
	struct v4l2_m2m_dev *m2m_dev;
	struct mutex dev_mutex;

	struct mutex job_lock;
	wait_queue_head_t req_wait;
	struct delayed_work timeout_work;

	struct sim_vdec_ctx *active_ctx;
	struct sim_vdec_ctx *cur_ctx;
	struct vb2_v4l2_buffer *active_src;
	struct vb2_v4l2_buffer *active_dst;
	struct media_request *active_req;
	u32 next_session_id;
	u32 next_seq;
	u32 active_seq;
	u32 active_session_id;
	u32 active_slot;
	bool job_in_flight;
	bool active_frame_written;
	bool req_pending_read;

	u32 reset_q[SIM_VDEC_RESET_CAP];
	size_t reset_rpos, reset_wpos, reset_count;

	u8 *req_buf;
	size_t req_len;
	struct sim_vdec_ctrl_blob blob;
};

static struct sim_vdec_dev *g_vdec;

static inline struct sim_vdec_ctx *fh_to_ctx(struct v4l2_fh *fh)
{
	return container_of(fh, struct sim_vdec_ctx, fh);
}

static void sim_vdec_queue_reset_locked(struct sim_vdec_dev *dev, u32 session_id)
{
	if (dev->reset_count >= SIM_VDEC_RESET_CAP) {
		dev->reset_rpos = (dev->reset_rpos + 1) % SIM_VDEC_RESET_CAP;
		dev->reset_count--;
	}
	dev->reset_q[dev->reset_wpos] = session_id;
	dev->reset_wpos = (dev->reset_wpos + 1) % SIM_VDEC_RESET_CAP;
	dev->reset_count++;
}

static void sim_vdec_fill_black_nv12(void *vaddr, size_t size, u32 bpl, u32 align_h)
{
	size_t y_bytes = (size_t)bpl * align_h;
	if (!vaddr || !size)
		return;
	if (y_bytes > size)
		y_bytes = size;
	memset(vaddr, 16, y_bytes);
	if (size > y_bytes)
		memset((u8 *)vaddr + y_bytes, 128, size - y_bytes);
}

static void sim_vdec_finish_job_locked(struct sim_vdec_dev *dev, bool ok)
{
	struct sim_vdec_ctx *ctx = dev->active_ctx;
	struct vb2_v4l2_buffer *src = dev->active_src;
	struct vb2_v4l2_buffer *dst = dev->active_dst;
	struct media_request *req = dev->active_req;

	if (!dev->job_in_flight)
		return;
	dev->job_in_flight = false;
	dev->req_pending_read = false;
	dev->active_frame_written = false;
	dev->active_ctx = NULL;
	dev->active_src = NULL;
	dev->active_dst = NULL;
	dev->active_req = NULL;

	if (ctx && req)
		v4l2_ctrl_request_complete(req, &ctx->hdl);
	if (dst)
		v4l2_m2m_buf_done(dst, ok ? VB2_BUF_STATE_DONE : VB2_BUF_STATE_ERROR);
	if (src)
		v4l2_m2m_buf_done(src, ok ? VB2_BUF_STATE_DONE : VB2_BUF_STATE_ERROR);
	if (ctx)
		v4l2_m2m_job_finish(dev->m2m_dev, ctx->fh.m2m_ctx);
}

static void sim_vdec_timeout_fn(struct work_struct *w)
{
	struct sim_vdec_dev *dev = container_of(to_delayed_work(w),
						struct sim_vdec_dev, timeout_work);
	mutex_lock(&dev->job_lock);
	if (dev->job_in_flight) {
		pr_warn_ratelimited("passport-sim-vdec: job timeout seq=%u sid=%u slot=%u\n",
				    dev->active_seq, dev->active_session_id, dev->active_slot);
		sim_vdec_finish_job_locked(dev, false);
	}
	mutex_unlock(&dev->job_lock);
}

static void sim_vdec_device_run(void *priv)
{
	struct sim_vdec_ctx *ctx = priv;
	struct sim_vdec_dev *dev = ctx->dev;
	struct vb2_v4l2_buffer *src = v4l2_m2m_next_src_buf(ctx->fh.m2m_ctx);
	struct vb2_v4l2_buffer *dst = v4l2_m2m_next_dst_buf(ctx->fh.m2m_ctx);
	struct media_request *req = NULL;
	struct sim_vdec_req_hdr hdr;
	const void *nal_ptr;
	u32 nal_size;
	u32 bpl, align_h;

	if (!src || !dst) {
		v4l2_m2m_job_finish(dev->m2m_dev, ctx->fh.m2m_ctx);
		return;
	}
	src = v4l2_m2m_src_buf_remove(ctx->fh.m2m_ctx);
	dst = v4l2_m2m_dst_buf_remove(ctx->fh.m2m_ctx);
	req = src->vb2_buf.req_obj.req;

	v4l2_ctrl_request_setup(req, &ctx->hdl);
	dst->vb2_buf.timestamp = src->vb2_buf.timestamp;
	dst->flags = src->flags;
	dst->field = ctx->dst_fmt.field;

	bpl = ctx->dst_fmt.bytesperline ? ctx->dst_fmt.bytesperline : ALIGN(ctx->dst_fmt.width, 32);
	align_h = ALIGN(ctx->dst_fmt.height, 32);
	vb2_set_plane_payload(&dst->vb2_buf, 0, ctx->dst_fmt.sizeimage);

	nal_ptr = vb2_plane_vaddr(&src->vb2_buf, 0);
	nal_size = vb2_get_plane_payload(&src->vb2_buf, 0);
	if (nal_size > SIM_VDEC_MAX_NAL)
		nal_size = SIM_VDEC_MAX_NAL;

	if (dst->vb2_buf.index < SIM_VDEC_MAX_SLOTS) {
		ctx->cap_vaddr[dst->vb2_buf.index] = vb2_plane_vaddr(&dst->vb2_buf, 0);
		ctx->cap_size[dst->vb2_buf.index] = vb2_plane_size(&dst->vb2_buf, 0);
	}

	mutex_lock(&dev->job_lock);
	memset(&dev->blob, 0, sizeof(dev->blob));
	if (ctx->c_sps && ctx->c_sps->p_cur.p)
		memcpy(&dev->blob.sps, ctx->c_sps->p_cur.p, sizeof(dev->blob.sps));
	if (ctx->c_pps && ctx->c_pps->p_cur.p)
		memcpy(&dev->blob.pps, ctx->c_pps->p_cur.p, sizeof(dev->blob.pps));
	if (ctx->c_sm && ctx->c_sm->p_cur.p)
		memcpy(&dev->blob.sm, ctx->c_sm->p_cur.p, sizeof(dev->blob.sm));
	if (ctx->c_slice && ctx->c_slice->p_cur.p)
		memcpy(&dev->blob.slice, ctx->c_slice->p_cur.p, sizeof(dev->blob.slice));
	if (ctx->c_dec && ctx->c_dec->p_cur.p)
		memcpy(&dev->blob.dec, ctx->c_dec->p_cur.p, sizeof(dev->blob.dec));

	if (!ctx->had_run) {
		ctx->had_run = true;
		ctx->session_id = ++dev->next_session_id;
		sim_vdec_queue_reset_locked(dev, ctx->session_id);
	}
	if (dst->vb2_buf.index < SIM_VDEC_MAX_SLOTS)
		ctx->slot_owned[dst->vb2_buf.index] = true;
	dev->cur_ctx = ctx;
	dev->active_ctx = ctx;
	dev->active_src = src;
	dev->active_dst = dst;
	dev->active_req = req;
	dev->active_seq = ++dev->next_seq;
	dev->active_session_id = ctx->session_id;
	dev->active_slot = dst->vb2_buf.index;
	dev->active_frame_written = false;
	dev->job_in_flight = true;

	memset(&hdr, 0, sizeof(hdr));
	hdr.msg_type = SIM_VDEC_MSG_REQ;
	hdr.session_id = ctx->session_id;
	hdr.seq = dev->active_seq;
	hdr.cap_slot = dev->active_slot;
	hdr.coded_w = ctx->src_fmt.width;
	hdr.coded_h = ctx->src_fmt.height;
	hdr.bpl = bpl;
	hdr.align_h = align_h;
	hdr.ts_ns = src->vb2_buf.timestamp;
	hdr.nal_size = nal_size;
	hdr.ctrl_blob_size = sizeof(dev->blob);

	memcpy(dev->req_buf, &hdr, sizeof(hdr));
	memcpy(dev->req_buf + sizeof(hdr), &dev->blob, sizeof(dev->blob));
	if (nal_ptr && nal_size)
		memcpy(dev->req_buf + sizeof(hdr) + sizeof(dev->blob), nal_ptr, nal_size);
	dev->req_len = sizeof(hdr) + sizeof(dev->blob) + nal_size;
	dev->req_pending_read = true;
	mutex_unlock(&dev->job_lock);

	schedule_delayed_work(&dev->timeout_work, msecs_to_jiffies(290));
	wake_up_interruptible(&dev->req_wait);
}

static const struct v4l2_m2m_ops sim_m2m_ops = {
	.device_run = sim_vdec_device_run,
};

/* VB2 ops */
static int sim_queue_setup(struct vb2_queue *vq, unsigned int *nbufs,
			   unsigned int *nplanes, unsigned int sizes[],
			   struct device *alloc_devs[])
{
	struct sim_vdec_ctx *ctx = vb2_get_drv_priv(vq);
	u32 sz = V4L2_TYPE_IS_OUTPUT(vq->type) ? ctx->src_fmt.sizeimage : ctx->dst_fmt.sizeimage;
	(void)alloc_devs;
	if (*nplanes)
		return sizes[0] < sz ? -EINVAL : 0;
	*nplanes = 1;
	sizes[0] = sz;
	if (*nbufs < 1) *nbufs = 1;
	if (*nbufs > SIM_VDEC_MAX_SLOTS) *nbufs = SIM_VDEC_MAX_SLOTS;
	return 0;
}

static int sim_buf_init(struct vb2_buffer *vb)
{
	struct sim_vdec_ctx *ctx = vb2_get_drv_priv(vb->vb2_queue);
	if (!V4L2_TYPE_IS_OUTPUT(vb->vb2_queue->type)) {
		u32 bpl = ctx->dst_fmt.bytesperline ? ctx->dst_fmt.bytesperline
						    : ALIGN(ctx->dst_fmt.width, 32);
		u32 ah = ALIGN(ctx->dst_fmt.height, 32);
		sim_vdec_fill_black_nv12(vb2_plane_vaddr(vb, 0),
					 vb2_plane_size(vb, 0), bpl, ah);
	}
	return 0;
}

static int sim_buf_out_validate(struct vb2_buffer *vb)
{
	struct vb2_v4l2_buffer *vbuf = to_vb2_v4l2_buffer(vb);
	vbuf->field = V4L2_FIELD_NONE;
	return 0;
}

static int sim_buf_prepare(struct vb2_buffer *vb)
{
	struct sim_vdec_ctx *ctx = vb2_get_drv_priv(vb->vb2_queue);
	u32 sz = V4L2_TYPE_IS_OUTPUT(vb->vb2_queue->type) ? ctx->src_fmt.sizeimage : ctx->dst_fmt.sizeimage;
	if (vb2_plane_size(vb, 0) < sz)
		return -EINVAL;
	if (!V4L2_TYPE_IS_OUTPUT(vb->vb2_queue->type)) {
		vb2_set_plane_payload(vb, 0, sz);
		if (vb->index < SIM_VDEC_MAX_SLOTS) {
			ctx->cap_vaddr[vb->index] = vb2_plane_vaddr(vb, 0);
			ctx->cap_size[vb->index] = vb2_plane_size(vb, 0);
		}
	}
	return 0;
}

static void sim_buf_queue(struct vb2_buffer *vb)
{
	struct sim_vdec_ctx *ctx = vb2_get_drv_priv(vb->vb2_queue);
	struct vb2_v4l2_buffer *vbuf = to_vb2_v4l2_buffer(vb);
	v4l2_m2m_buf_queue(ctx->fh.m2m_ctx, vbuf);
}

static void sim_buf_request_complete(struct vb2_buffer *vb)
{
	struct sim_vdec_ctx *ctx = vb2_get_drv_priv(vb->vb2_queue);
	v4l2_ctrl_request_complete(vb->req_obj.req, &ctx->hdl);
}

static void sim_stop_streaming(struct vb2_queue *vq)
{
	struct sim_vdec_ctx *ctx = vb2_get_drv_priv(vq);
	struct vb2_v4l2_buffer *vbuf;

	cancel_delayed_work_sync(&ctx->dev->timeout_work);
	mutex_lock(&ctx->dev->job_lock);
	if (ctx->dev->job_in_flight && ctx->dev->active_ctx == ctx)
		sim_vdec_finish_job_locked(ctx->dev, false);
	if (ctx->had_run) {
		ctx->had_run = false;
		ctx->session_id = ++ctx->dev->next_session_id;
		sim_vdec_queue_reset_locked(ctx->dev, ctx->session_id);
	}
	if (ctx->dev->cur_ctx == ctx)
		ctx->dev->cur_ctx = NULL;
	memset(ctx->slot_owned, 0, sizeof(ctx->slot_owned));
	mutex_unlock(&ctx->dev->job_lock);
	wake_up_interruptible(&ctx->dev->req_wait);

	for (;;) {
		if (V4L2_TYPE_IS_OUTPUT(vq->type))
			vbuf = v4l2_m2m_src_buf_remove(ctx->fh.m2m_ctx);
		else
			vbuf = v4l2_m2m_dst_buf_remove(ctx->fh.m2m_ctx);
		if (!vbuf)
			break;
		if (vbuf->vb2_buf.req_obj.req)
			v4l2_ctrl_request_complete(vbuf->vb2_buf.req_obj.req, &ctx->hdl);
		v4l2_m2m_buf_done(vbuf, VB2_BUF_STATE_ERROR);
	}
	if (!V4L2_TYPE_IS_OUTPUT(vq->type)) {
		memset(ctx->cap_vaddr, 0, sizeof(ctx->cap_vaddr));
		memset(ctx->cap_size, 0, sizeof(ctx->cap_size));
	}
}

static const struct vb2_ops sim_vb2_ops = {
	.queue_setup = sim_queue_setup,
	.buf_init = sim_buf_init,
	.buf_out_validate = sim_buf_out_validate,
	.buf_prepare = sim_buf_prepare,
	.buf_queue = sim_buf_queue,
	.buf_request_complete = sim_buf_request_complete,
	.stop_streaming = sim_stop_streaming,
	.wait_prepare = vb2_ops_wait_prepare,
	.wait_finish = vb2_ops_wait_finish,
};

static int sim_queue_init(void *priv, struct vb2_queue *src_vq, struct vb2_queue *dst_vq)
{
	struct sim_vdec_ctx *ctx = priv;
	int ret;

	src_vq->type = V4L2_BUF_TYPE_VIDEO_OUTPUT;
	src_vq->io_modes = VB2_MMAP | VB2_DMABUF;
	src_vq->drv_priv = ctx;
	src_vq->buf_struct_size = sizeof(struct v4l2_m2m_buffer);
	src_vq->ops = &sim_vb2_ops;
	src_vq->mem_ops = &vb2_dma_contig_memops;
	src_vq->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_COPY;
	src_vq->lock = &ctx->lock;
	src_vq->dev = &ctx->dev->pdev->dev;
	src_vq->supports_requests = 1;
	src_vq->requires_requests = 1;
	ret = vb2_queue_init(src_vq);
	if (ret)
		return ret;

	dst_vq->type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	dst_vq->io_modes = VB2_MMAP | VB2_DMABUF;
	dst_vq->drv_priv = ctx;
	dst_vq->buf_struct_size = sizeof(struct v4l2_m2m_buffer);
	dst_vq->ops = &sim_vb2_ops;
	dst_vq->mem_ops = &vb2_dma_contig_memops;
	dst_vq->timestamp_flags = V4L2_BUF_FLAG_TIMESTAMP_COPY;
	dst_vq->lock = &ctx->lock;
	dst_vq->dev = &ctx->dev->pdev->dev;
	return vb2_queue_init(dst_vq);
}

/* V4L2 ioctls */
static int sim_querycap(struct file *f, void *priv, struct v4l2_capability *cap)
{
	(void)f; (void)priv;
	strscpy(cap->driver, SIM_VDEC_NAME, sizeof(cap->driver));
	strscpy(cap->card, SIM_VDEC_NAME, sizeof(cap->card));
	strscpy(cap->bus_info, "platform:" SIM_VDEC_NAME, sizeof(cap->bus_info));
	cap->device_caps = V4L2_CAP_VIDEO_M2M | V4L2_CAP_STREAMING;
	cap->capabilities = cap->device_caps | V4L2_CAP_DEVICE_CAPS;
	return 0;
}

static int sim_enum_fmt_out(struct file *f, void *priv, struct v4l2_fmtdesc *fd)
{
	(void)f; (void)priv;
	if (fd->index != 0) return -EINVAL;
	fd->pixelformat = V4L2_PIX_FMT_H264_SLICE;
	return 0;
}

static int sim_enum_fmt_cap(struct file *f, void *priv, struct v4l2_fmtdesc *fd)
{
	(void)f; (void)priv;
	if (fd->index != 0) return -EINVAL;
	fd->pixelformat = V4L2_PIX_FMT_SUNXI_TILED_NV12;
	return 0;
}

static void sim_calc_dst_fmt(struct v4l2_pix_format *pix, u32 w, u32 h)
{
	u32 bpl = ALIGN(max_t(u32, w, 16), 32);
	u32 ah = ALIGN(max_t(u32, h, 16), 32);
	pix->width = w;
	pix->height = ah;
	pix->pixelformat = V4L2_PIX_FMT_SUNXI_TILED_NV12;
	pix->field = V4L2_FIELD_NONE;
	pix->bytesperline = bpl;
	pix->sizeimage = bpl * ah * 3 / 2;
}

static int sim_g_fmt(struct file *f, void *priv, struct v4l2_format *fmt)
{
	struct sim_vdec_ctx *ctx = fh_to_ctx(priv);
	(void)f;
	if (fmt->type == V4L2_BUF_TYPE_VIDEO_OUTPUT)
		fmt->fmt.pix = ctx->src_fmt;
	else if (fmt->type == V4L2_BUF_TYPE_VIDEO_CAPTURE)
		fmt->fmt.pix = ctx->dst_fmt;
	else
		return -EINVAL;
	return 0;
}

static int sim_s_fmt_out(struct file *f, void *priv, struct v4l2_format *fmt)
{
	struct sim_vdec_ctx *ctx = fh_to_ctx(priv);
	(void)f;
	fmt->fmt.pix.pixelformat = V4L2_PIX_FMT_H264_SLICE;
	fmt->fmt.pix.field = V4L2_FIELD_NONE;
	if (fmt->fmt.pix.width < 16) fmt->fmt.pix.width = 360;
	if (fmt->fmt.pix.height < 16) fmt->fmt.pix.height = 640;
	if (fmt->fmt.pix.sizeimage < 64 * 1024) fmt->fmt.pix.sizeimage = 512 * 1024;
	if (fmt->fmt.pix.sizeimage > SIM_VDEC_MAX_NAL) fmt->fmt.pix.sizeimage = SIM_VDEC_MAX_NAL;
	ctx->src_fmt = fmt->fmt.pix;
	sim_calc_dst_fmt(&ctx->dst_fmt, fmt->fmt.pix.width, fmt->fmt.pix.height);
	return 0;
}

static int sim_s_fmt_cap(struct file *f, void *priv, struct v4l2_format *fmt)
{
	struct sim_vdec_ctx *ctx = fh_to_ctx(priv);
	(void)f;
	sim_calc_dst_fmt(&fmt->fmt.pix,
			 fmt->fmt.pix.width ? fmt->fmt.pix.width : ctx->src_fmt.width,
			 fmt->fmt.pix.height ? fmt->fmt.pix.height : ctx->src_fmt.height);
	ctx->dst_fmt = fmt->fmt.pix;
	return 0;
}

static const struct v4l2_ioctl_ops sim_ioctl_ops = {
	.vidioc_querycap = sim_querycap,
	.vidioc_enum_fmt_vid_out = sim_enum_fmt_out,
	.vidioc_enum_fmt_vid_cap = sim_enum_fmt_cap,
	.vidioc_g_fmt_vid_out = sim_g_fmt,
	.vidioc_g_fmt_vid_cap = sim_g_fmt,
	.vidioc_try_fmt_vid_out = sim_s_fmt_out,
	.vidioc_try_fmt_vid_cap = sim_s_fmt_cap,
	.vidioc_s_fmt_vid_out = sim_s_fmt_out,
	.vidioc_s_fmt_vid_cap = sim_s_fmt_cap,
	.vidioc_reqbufs = v4l2_m2m_ioctl_reqbufs,
	.vidioc_querybuf = v4l2_m2m_ioctl_querybuf,
	.vidioc_qbuf = v4l2_m2m_ioctl_qbuf,
	.vidioc_dqbuf = v4l2_m2m_ioctl_dqbuf,
	.vidioc_create_bufs = v4l2_m2m_ioctl_create_bufs,
	.vidioc_prepare_buf = v4l2_m2m_ioctl_prepare_buf,
	.vidioc_expbuf = v4l2_m2m_ioctl_expbuf,
	.vidioc_streamon = v4l2_m2m_ioctl_streamon,
	.vidioc_streamoff = v4l2_m2m_ioctl_streamoff,
	.vidioc_subscribe_event = v4l2_ctrl_subscribe_event,
	.vidioc_unsubscribe_event = v4l2_event_unsubscribe,
};

static int sim_init_ctrls(struct sim_vdec_ctx *ctx)
{
	static const struct v4l2_ctrl_config cfg_sps = {
		.id = V4L2_CID_MPEG_VIDEO_H264_SPS,
	};
	static const struct v4l2_ctrl_config cfg_pps = {
		.id = V4L2_CID_MPEG_VIDEO_H264_PPS,
	};
	static const struct v4l2_ctrl_config cfg_sm = {
		.id = V4L2_CID_MPEG_VIDEO_H264_SCALING_MATRIX,
	};
	static const struct v4l2_ctrl_config cfg_slice = {
		.id = V4L2_CID_MPEG_VIDEO_H264_SLICE_PARAMS,
	};
	static const struct v4l2_ctrl_config cfg_dec = {
		.id = V4L2_CID_MPEG_VIDEO_H264_DECODE_PARAMS,
	};
	struct v4l2_ctrl_handler *hdl = &ctx->hdl;

	v4l2_ctrl_handler_init(hdl, 8);
	ctx->c_sps = v4l2_ctrl_new_custom(hdl, &cfg_sps, NULL);
	ctx->c_pps = v4l2_ctrl_new_custom(hdl, &cfg_pps, NULL);
	ctx->c_sm = v4l2_ctrl_new_custom(hdl, &cfg_sm, NULL);
	ctx->c_slice = v4l2_ctrl_new_custom(hdl, &cfg_slice, NULL);
	ctx->c_dec = v4l2_ctrl_new_custom(hdl, &cfg_dec, NULL);
	v4l2_ctrl_new_std_menu(hdl, NULL, V4L2_CID_MPEG_VIDEO_H264_DECODE_MODE,
			       V4L2_MPEG_VIDEO_H264_DECODE_MODE_FRAME_BASED, 0,
			       V4L2_MPEG_VIDEO_H264_DECODE_MODE_SLICE_BASED);
	v4l2_ctrl_new_std_menu(hdl, NULL, V4L2_CID_MPEG_VIDEO_H264_START_CODE,
			       V4L2_MPEG_VIDEO_H264_START_CODE_ANNEX_B, 0,
			       V4L2_MPEG_VIDEO_H264_START_CODE_NONE);
	if (hdl->error) {
		int err = hdl->error;
		v4l2_ctrl_handler_free(hdl);
		return err;
	}
	return 0;
}

static int sim_open(struct file *file)
{
	struct sim_vdec_dev *dev = video_drvdata(file);
	struct sim_vdec_ctx *ctx;
	int ret;

	ctx = kzalloc(sizeof(*ctx), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;
	ctx->dev = dev;
	mutex_init(&ctx->lock);

	ret = sim_init_ctrls(ctx);
	if (ret) {
		kfree(ctx);
		return ret;
	}

	ctx->src_fmt.width = 360;
	ctx->src_fmt.height = 640;
	ctx->src_fmt.pixelformat = V4L2_PIX_FMT_H264_SLICE;
	ctx->src_fmt.field = V4L2_FIELD_NONE;
	ctx->src_fmt.sizeimage = 512 * 1024;
	sim_calc_dst_fmt(&ctx->dst_fmt, 360, 640);

	v4l2_fh_init(&ctx->fh, &dev->vfd);
	ctx->fh.ctrl_handler = &ctx->hdl;
	ctx->fh.m2m_ctx = v4l2_m2m_ctx_init(dev->m2m_dev, ctx, sim_queue_init);
	if (IS_ERR(ctx->fh.m2m_ctx)) {
		ret = PTR_ERR(ctx->fh.m2m_ctx);
		v4l2_ctrl_handler_free(&ctx->hdl);
		kfree(ctx);
		return ret;
	}

	mutex_lock(&dev->job_lock);
	ctx->session_id = 0;
	ctx->had_run = false;
	mutex_unlock(&dev->job_lock);

	file->private_data = &ctx->fh;
	v4l2_fh_add(&ctx->fh);
	return 0;
}

static int sim_release(struct file *file)
{
	struct sim_vdec_ctx *ctx = fh_to_ctx(file->private_data);
	struct sim_vdec_dev *dev = ctx->dev;

	cancel_delayed_work_sync(&dev->timeout_work);
	mutex_lock(&dev->job_lock);
	if (dev->job_in_flight && dev->active_ctx == ctx)
		sim_vdec_finish_job_locked(dev, false);
	if (dev->cur_ctx == ctx)
		dev->cur_ctx = NULL;
	memset(ctx->slot_owned, 0, sizeof(ctx->slot_owned));
	if (ctx->had_run) {
		ctx->had_run = false;
		sim_vdec_queue_reset_locked(dev, ++dev->next_session_id);
		mutex_unlock(&dev->job_lock);
		wake_up_interruptible(&dev->req_wait);
	} else {
		mutex_unlock(&dev->job_lock);
	}

	v4l2_m2m_ctx_release(ctx->fh.m2m_ctx);
	v4l2_fh_del(&ctx->fh);
	v4l2_fh_exit(&ctx->fh);
	v4l2_ctrl_handler_free(&ctx->hdl);
	kfree(ctx);
	return 0;
}

static const struct v4l2_file_operations sim_fops = {
	.owner = THIS_MODULE,
	.open = sim_open,
	.release = sim_release,
	.poll = v4l2_m2m_fop_poll,
	.unlocked_ioctl = video_ioctl2,
	.mmap = v4l2_m2m_fop_mmap,
};

static const struct media_device_ops sim_m2m_media_ops = {
	.req_validate = vb2_request_validate,
	.req_queue = v4l2_m2m_request_queue,
};

/* Userspace bridge: /dev/passport_sim_vdec */
static __poll_t sim_ctl_poll(struct file *f, poll_table *wait)
{
	bool ready;
	poll_wait(f, &g_vdec->req_wait, wait);
	mutex_lock(&g_vdec->job_lock);
	ready = (g_vdec->reset_count > 0) ||
		(g_vdec->req_pending_read && g_vdec->req_len > 0);
	mutex_unlock(&g_vdec->job_lock);
	return ready ? (EPOLLIN | EPOLLRDNORM) : 0;
}

static ssize_t sim_ctl_read(struct file *f, char __user *buf, size_t count, loff_t *ppos)
{
	ssize_t ret = -EAGAIN;
	(void)f; (void)ppos;

	mutex_lock(&g_vdec->job_lock);
	if (g_vdec->reset_count > 0) {
		struct sim_vdec_reset_pkt rp;
		if (count < sizeof(rp)) {
			ret = -EMSGSIZE;
		} else {
			rp.msg_type = SIM_VDEC_MSG_RESET;
			rp.session_id = g_vdec->reset_q[g_vdec->reset_rpos];
			if (copy_to_user(buf, &rp, sizeof(rp))) {
				ret = -EFAULT;
			} else {
				g_vdec->reset_rpos = (g_vdec->reset_rpos + 1) % SIM_VDEC_RESET_CAP;
				g_vdec->reset_count--;
				ret = (ssize_t)sizeof(rp);
			}
		}
	} else if (g_vdec->req_pending_read && g_vdec->req_len > 0) {
		if (count < g_vdec->req_len) {
			ret = -EMSGSIZE;
		} else if (copy_to_user(buf, g_vdec->req_buf, g_vdec->req_len)) {
			ret = -EFAULT;
		} else {
			ret = (ssize_t)g_vdec->req_len;
			g_vdec->req_pending_read = false;
		}
	}
	mutex_unlock(&g_vdec->job_lock);
	return ret;
}

static ssize_t sim_ctl_write(struct file *f, const char __user *buf, size_t count, loff_t *ppos)
{
	struct sim_vdec_reply_hdr rh;
	(void)f; (void)ppos;

	if (count < sizeof(rh))
		return -EINVAL;
	if (copy_from_user(&rh, buf, sizeof(rh)))
		return -EFAULT;

	if (rh.msg_type == SIM_VDEC_MSG_FRAME) {
		size_t need = sizeof(rh) + rh.data_len;
		if (rh.data_len == 0 || rh.data_len > SIM_VDEC_MAX_FRAME || count < need)
			return -EINVAL;
		mutex_lock(&g_vdec->job_lock);
		if (g_vdec->cur_ctx &&
		    rh.session_id == g_vdec->cur_ctx->session_id &&
		    rh.seq_or_slot < SIM_VDEC_MAX_SLOTS &&
		    g_vdec->cur_ctx->slot_owned[rh.seq_or_slot] &&
		    g_vdec->cur_ctx->cap_vaddr[rh.seq_or_slot] &&
		    rh.data_len <= g_vdec->cur_ctx->cap_size[rh.seq_or_slot]) {
			if (copy_from_user(g_vdec->cur_ctx->cap_vaddr[rh.seq_or_slot],
					   buf + sizeof(rh), rh.data_len)) {
				mutex_unlock(&g_vdec->job_lock);
				return -EFAULT;
			}
			if (rh.seq_or_slot == g_vdec->active_slot)
				g_vdec->active_frame_written = true;
		} else {
			pr_debug("passport-sim-vdec: dropped stale/mismatched frame sid=%u(cur=%u) slot=%u\n",
				 rh.session_id,
				 g_vdec->cur_ctx ? g_vdec->cur_ctx->session_id : 0u,
				 rh.seq_or_slot);
		}
		mutex_unlock(&g_vdec->job_lock);
		return (ssize_t)need;
	}

	if (rh.msg_type == SIM_VDEC_MSG_DONE) {
		cancel_delayed_work_sync(&g_vdec->timeout_work);
		mutex_lock(&g_vdec->job_lock);
		if (g_vdec->job_in_flight &&
		    rh.session_id == g_vdec->active_session_id &&
		    rh.seq_or_slot == g_vdec->active_seq) {
			bool ok = (rh.status_or_w == 0);
			if (ok && !g_vdec->active_frame_written) {
				pr_warn_ratelimited("passport-sim-vdec: DONE without FRAME seq=%u sid=%u slot=%u\n",
						    rh.seq_or_slot, rh.session_id, g_vdec->active_slot);
			}
			sim_vdec_finish_job_locked(g_vdec, ok);
		}
		mutex_unlock(&g_vdec->job_lock);
		return (ssize_t)sizeof(rh);
	}

	return -EINVAL;
}

static const struct file_operations sim_ctl_fops = {
	.owner = THIS_MODULE,
	.read = sim_ctl_read,
	.write = sim_ctl_write,
	.poll = sim_ctl_poll,
};

static struct miscdevice sim_ctl_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "passport_sim_vdec",
	.fops = &sim_ctl_fops,
};

static int __init sim_vdec_init(void)
{
	struct platform_device *pdev;
	int ret;

	pdev = platform_device_register_simple("passport-sim-vdec", -1, NULL, 0);
	if (IS_ERR(pdev))
		return PTR_ERR(pdev);

	dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(32));

	g_vdec = devm_kzalloc(&pdev->dev, sizeof(*g_vdec), GFP_KERNEL);
	if (!g_vdec)
		return -ENOMEM;
	g_vdec->pdev = pdev;
	mutex_init(&g_vdec->dev_mutex);
	mutex_init(&g_vdec->job_lock);
	init_waitqueue_head(&g_vdec->req_wait);
	INIT_DELAYED_WORK(&g_vdec->timeout_work, sim_vdec_timeout_fn);

	g_vdec->req_buf = vzalloc(sizeof(struct sim_vdec_req_hdr) +
				  sizeof(struct sim_vdec_ctrl_blob) + SIM_VDEC_MAX_NAL);
	if (!g_vdec->req_buf)
		return -ENOMEM;

	g_vdec->mdev.dev = &pdev->dev;
	strscpy(g_vdec->mdev.model, SIM_VDEC_NAME, sizeof(g_vdec->mdev.model));
	strscpy(g_vdec->mdev.driver_name, SIM_VDEC_NAME, sizeof(g_vdec->mdev.driver_name));
	strscpy(g_vdec->mdev.bus_info, "platform:" SIM_VDEC_NAME, sizeof(g_vdec->mdev.bus_info));
	media_device_init(&g_vdec->mdev);
	g_vdec->mdev.ops = &sim_m2m_media_ops;

	strscpy(g_vdec->v4l2_dev.name, SIM_VDEC_NAME, sizeof(g_vdec->v4l2_dev.name));
	ret = v4l2_device_register(&pdev->dev, &g_vdec->v4l2_dev);
	if (ret)
		return ret;
	g_vdec->v4l2_dev.mdev = &g_vdec->mdev;

	g_vdec->m2m_dev = v4l2_m2m_init(&sim_m2m_ops);
	if (IS_ERR(g_vdec->m2m_dev))
		return PTR_ERR(g_vdec->m2m_dev);

	strscpy(g_vdec->vfd.name, SIM_VDEC_NAME, sizeof(g_vdec->vfd.name));
	g_vdec->vfd.fops = &sim_fops;
	g_vdec->vfd.ioctl_ops = &sim_ioctl_ops;
	g_vdec->vfd.release = video_device_release_empty;
	g_vdec->vfd.lock = &g_vdec->dev_mutex;
	g_vdec->vfd.v4l2_dev = &g_vdec->v4l2_dev;
	g_vdec->vfd.vfl_dir = VFL_DIR_M2M;
	g_vdec->vfd.device_caps = V4L2_CAP_VIDEO_M2M | V4L2_CAP_STREAMING;
	video_set_drvdata(&g_vdec->vfd, g_vdec);

	ret = video_register_device(&g_vdec->vfd, VFL_TYPE_GRABBER, 0);
	if (ret)
		return ret;
	ret = v4l2_m2m_register_media_controller(g_vdec->m2m_dev, &g_vdec->vfd,
						 MEDIA_ENT_F_PROC_VIDEO_DECODER);
	if (ret)
		return ret;
	ret = media_device_register(&g_vdec->mdev);
	if (ret)
		return ret;
	ret = misc_register(&sim_ctl_misc);
	if (ret)
		return ret;

	pr_info("passport-sim-vdec: registered /dev/video%d + /dev/media0 (driver=cedrus, session-safe)\n",
		g_vdec->vfd.num);
	return 0;
}

static void __exit sim_vdec_exit(void)
{
	misc_deregister(&sim_ctl_misc);
	if (g_vdec) {
		cancel_delayed_work_sync(&g_vdec->timeout_work);
		media_device_unregister(&g_vdec->mdev);
		v4l2_m2m_unregister_media_controller(g_vdec->m2m_dev);
		video_unregister_device(&g_vdec->vfd);
		v4l2_m2m_release(g_vdec->m2m_dev);
		v4l2_device_unregister(&g_vdec->v4l2_dev);
		media_device_cleanup(&g_vdec->mdev);
		vfree(g_vdec->req_buf);
		platform_device_unregister(g_vdec->pdev);
	}
}

module_init(sim_vdec_init);
module_exit(sim_vdec_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Passport QEMU virtual Cedrus V4L2 stateless H.264 decoder");
