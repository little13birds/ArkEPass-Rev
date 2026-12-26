// SPDX-License-Identifier: GPL-2.0-only
/*
 * Virtual multi-plane DRM/KMS + backlight driver for Passport QEMU simulator.
 * Exposes 1 CRTC (360x640@40Hz) and 3 universal planes (VIDEO/OVERLAY/UI)
 * supporting NV12 (incl. DRM_FORMAT_MOD_ALLWINNER_TILED via PRIME dmabuf),
 * RGB565, ARGB1555, ARGB8888, XRGB8888 with zpos, alpha, crop and scaling.
 * Periodically re-composites single-buffered direct-mapped UI FBs at 20 Hz.
 */
#include <linux/backlight.h>
#include <linux/fb.h>
#include <linux/hrtimer.h>
#include <linux/kobject.h>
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

#include <drm/drm_atomic.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_connector.h>
#include <drm/drm_crtc.h>
#include <drm/drm_drv.h>
#include <drm/drm_encoder.h>
#include <drm/drm_fb_cma_helper.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_gem_cma_helper.h>
#include <drm/drm_gem_framebuffer_helper.h>
#include <drm/drm_plane.h>
#include <drm/drm_prime.h>
#include <drm/drm_probe_helper.h>
#include <drm/drm_vblank.h>

#define SIM_W 360
#define SIM_H 640
#define SIM_NUM_PLANES 3
#define SIM_FRAME_BYTES (SIM_W * SIM_H * 4)
#define SIM_VBLANK_NS 25000000LL /* 40 Hz */

static const u32 sim_formats[] = {
	DRM_FORMAT_XRGB8888,
	DRM_FORMAT_ARGB8888,
	DRM_FORMAT_RGB565,
	DRM_FORMAT_ARGB1555,
	DRM_FORMAT_C8,
	DRM_FORMAT_NV12,
};

static const u64 sim_modifiers[] = {
	DRM_FORMAT_MOD_ALLWINNER_TILED,
	DRM_FORMAT_MOD_LINEAR,
	DRM_FORMAT_MOD_INVALID,
};

struct sim_drm_dev {
	struct drm_device drm;
	struct drm_plane planes[SIM_NUM_PLANES];
	struct drm_crtc crtc;
	struct drm_encoder encoder;
	struct drm_connector connector;
	struct backlight_device *bl;
	struct hrtimer vblank_timer;
	struct work_struct scanout_work;
	struct mutex comp_lock;
	wait_queue_head_t fb_wait;
	u32 *comp_buf;
	u32 *prev_buf;
	u32 palette[256];
	struct kobject *pal_kobj;
	u32 frame_seq;
	u32 read_seq;
	u32 vblank_ticks;
	bool crtc_active;
	int bl_power;
	int bl_brightness;
};

static struct sim_drm_dev *g_sim;

static inline u32 rgb565_to_argb(u16 p)
{
	u32 r = ((p >> 11) & 0x1f) * 255 / 31;
	u32 g = ((p >> 5) & 0x3f) * 255 / 63;
	u32 b = (p & 0x1f) * 255 / 31;
	return 0xff000000u | (r << 16) | (g << 8) | b;
}

static inline u32 argb1555_to_argb(u16 p)
{
	u32 a = (p & 0x8000u) ? 0xffu : 0x00u;
	u32 r = ((p >> 10) & 0x1f) * 255 / 31;
	u32 g = ((p >> 5) & 0x1f) * 255 / 31;
	u32 b = (p & 0x1f) * 255 / 31;
	return (a << 24) | (r << 16) | (g << 8) | b;
}

static inline u32 yuv_to_argb(int y, int u, int v)
{
	int c = y - 16;
	int d = u - 128;
	int e = v - 128;
	int r = (298 * c + 409 * e + 128) >> 8;
	int g = (298 * c - 100 * d - 208 * e + 128) >> 8;
	int b = (298 * c + 516 * d + 128) >> 8;
	r = clamp_t(int, r, 0, 255);
	g = clamp_t(int, g, 0, 255);
	b = clamp_t(int, b, 0, 255);
	return 0xff000000u | ((u32)r << 16) | ((u32)g << 8) | (u32)b;
}

static inline u32 blend_px(u32 dst, u32 src, u32 plane_alpha)
{
	u32 sa = ((src >> 24) & 0xffu) * plane_alpha / 255u;
	u32 inv, r, g, b;
	if (sa == 0)
		return dst;
	if (sa == 255u)
		return 0xff000000u | (src & 0x00ffffffu);
	inv = 255u - sa;
	r = (((src >> 16) & 0xffu) * sa + ((dst >> 16) & 0xffu) * inv) / 255u;
	g = (((src >> 8) & 0xffu) * sa + ((dst >> 8) & 0xffu) * inv) / 255u;
	b = ((src & 0xffu) * sa + (dst & 0xffu) * inv) / 255u;
	return 0xff000000u | (r << 16) | (g << 8) | b;
}

static void sim_composite(struct sim_drm_dev *sim, bool force)
{
	int order[SIM_NUM_PLANES] = {0, 1, 2};
	bool changed;
	int i, j;

	mutex_lock(&sim->comp_lock);
	memset(sim->comp_buf, 0, SIM_FRAME_BYTES);

	for (i = 0; i < SIM_NUM_PLANES; i++) {
		for (j = i + 1; j < SIM_NUM_PLANES; j++) {
			unsigned int zi = sim->planes[order[i]].state ? sim->planes[order[i]].state->normalized_zpos : 0;
			unsigned int zj = sim->planes[order[j]].state ? sim->planes[order[j]].state->normalized_zpos : 0;
			if (zj < zi || (zj == zi && order[j] < order[i])) {
				int tmp = order[i];
				order[i] = order[j];
				order[j] = tmp;
			}
		}
	}

	for (i = 0; i < SIM_NUM_PLANES; i++) {
		struct drm_plane_state *st = sim->planes[order[i]].state;
		struct drm_framebuffer *fb;
		struct drm_gem_cma_object *cma, *cma_uv;
		u8 *src_y, *src_uv;
		u32 fmt, plane_alpha;
		int dx0, dy0, dw, dh, x, y;
		int src_x, src_y0, src_w, src_h;
		int crtc_w, crtc_h;

		if (!st || !st->visible || !st->fb)
			continue;
		fb = st->fb;
		cma = drm_fb_cma_get_gem_obj(fb, 0);
		if (!cma || !cma->vaddr)
			continue;
		fmt = fb->format->format;
		plane_alpha = st->alpha >> 8;

		crtc_w = (int)st->crtc_w;
		crtc_h = (int)st->crtc_h;
		if (crtc_w <= 0 || crtc_h <= 0)
			continue;

		src_x = st->src_x >> 16;
		src_y0 = st->src_y >> 16;
		src_w = st->src_w >> 16;
		src_h = st->src_h >> 16;
		if (src_w <= 0) src_w = (int)fb->width;
		if (src_h <= 0) src_h = (int)fb->height;

		dx0 = max(0, st->crtc_x);
		dy0 = max(0, st->crtc_y);
		dw = min((int)SIM_W, st->crtc_x + crtc_w) - dx0;
		dh = min((int)SIM_H, st->crtc_y + crtc_h) - dy0;
		if (dw <= 0 || dh <= 0)
			continue;

		if (fmt == DRM_FORMAT_NV12) {
			cma_uv = drm_fb_cma_get_gem_obj(fb, 1);
			if (!cma_uv || !cma_uv->vaddr)
				continue;
			src_y = (u8 *)cma->vaddr + fb->offsets[0];
			src_uv = (u8 *)cma_uv->vaddr + fb->offsets[1];
			for (y = 0; y < dh; y++) {
				int sy = src_y0 + (dy0 + y - st->crtc_y) * src_h / crtc_h;
				u32 *dst_row;
				const u8 *y_row, *uv_row;
				if (sy < 0 || sy >= (int)fb->height)
					continue;
				dst_row = sim->comp_buf + (dy0 + y) * SIM_W + dx0;
				y_row = src_y + sy * fb->pitches[0];
				uv_row = src_uv + (sy >> 1) * fb->pitches[1];
				for (x = 0; x < dw; x++) {
					int sx = src_x + (dx0 + x - st->crtc_x) * src_w / crtc_w;
					int u_idx;
					u32 argb;
					if (sx < 0 || sx >= (int)fb->width)
						continue;
					u_idx = (sx & ~1);
					argb = yuv_to_argb(y_row[sx], uv_row[u_idx], uv_row[u_idx + 1]);
					dst_row[x] = blend_px(dst_row[x], argb, plane_alpha);
				}
			}
			continue;
		}

		src_y = (u8 *)cma->vaddr + fb->offsets[0];
		for (y = 0; y < dh; y++) {
			int sy = src_y0 + (dy0 + y - st->crtc_y) * src_h / crtc_h;
			u32 *dst_row;
			u8 *src_row;
			if (sy < 0 || sy >= (int)fb->height)
				continue;
			dst_row = sim->comp_buf + (dy0 + y) * SIM_W + dx0;
			src_row = src_y + sy * fb->pitches[0];
			for (x = 0; x < dw; x++) {
				int sx = src_x + (dx0 + x - st->crtc_x) * src_w / crtc_w;
				u32 argb = 0xff000000u;
				if (sx < 0 || sx >= (int)fb->width)
					continue;
				if (fmt == DRM_FORMAT_XRGB8888)
					argb = 0xff000000u | (((u32 *)src_row)[sx] & 0x00ffffffu);
				else if (fmt == DRM_FORMAT_ARGB8888)
					argb = ((u32 *)src_row)[sx];
				else if (fmt == DRM_FORMAT_RGB565)
					argb = rgb565_to_argb(((u16 *)src_row)[sx]);
				else if (fmt == DRM_FORMAT_ARGB1555)
					argb = argb1555_to_argb(((u16 *)src_row)[sx]);
				else if (fmt == DRM_FORMAT_C8)
					argb = sim->palette[src_row[sx]];
				dst_row[x] = blend_px(dst_row[x], argb, plane_alpha);
			}
		}
	}

	changed = force || !sim->prev_buf ||
		  (memcmp(sim->comp_buf, sim->prev_buf, SIM_FRAME_BYTES) != 0);
	if (changed) {
		if (sim->prev_buf)
			memcpy(sim->prev_buf, sim->comp_buf, SIM_FRAME_BYTES);
		sim->frame_seq++;
		mutex_unlock(&sim->comp_lock);
		wake_up_interruptible(&sim->fb_wait);
	} else {
		mutex_unlock(&sim->comp_lock);
	}
}

static void sim_scanout_work_fn(struct work_struct *w)
{
	struct sim_drm_dev *sim = container_of(w, struct sim_drm_dev, scanout_work);
	if (!READ_ONCE(sim->crtc_active))
		return;
	if (mutex_trylock(&sim->drm.mode_config.mutex)) {
		sim_composite(sim, false);
		mutex_unlock(&sim->drm.mode_config.mutex);
	}
}

static enum hrtimer_restart sim_vblank_cb(struct hrtimer *t)
{
	struct sim_drm_dev *sim = container_of(t, struct sim_drm_dev, vblank_timer);
	drm_crtc_handle_vblank(&sim->crtc);
	if (READ_ONCE(sim->crtc_active)) {
		sim->vblank_ticks++;
		schedule_work(&sim->scanout_work);
	}
	hrtimer_forward_now(t, ns_to_ktime(SIM_VBLANK_NS));
	return HRTIMER_RESTART;
}

static void sim_crtc_enable(struct drm_crtc *crtc, struct drm_crtc_state *old)
{
	struct sim_drm_dev *sim = container_of(crtc, struct sim_drm_dev, crtc);
	WRITE_ONCE(sim->crtc_active, true);
	drm_crtc_vblank_on(crtc);
	hrtimer_start(&sim->vblank_timer, ns_to_ktime(SIM_VBLANK_NS), HRTIMER_MODE_REL);
}

static void sim_crtc_disable(struct drm_crtc *crtc, struct drm_crtc_state *old)
{
	struct sim_drm_dev *sim = container_of(crtc, struct sim_drm_dev, crtc);
	WRITE_ONCE(sim->crtc_active, false);
	hrtimer_cancel(&sim->vblank_timer);
	cancel_work_sync(&sim->scanout_work);
	drm_crtc_vblank_off(crtc);
}

static void sim_crtc_atomic_flush(struct drm_crtc *crtc, struct drm_crtc_state *old)
{
	struct drm_pending_vblank_event *ev = crtc->state->event;
	struct sim_drm_dev *sim = container_of(crtc, struct sim_drm_dev, crtc);
	sim_composite(sim, true);
	if (ev) {
		unsigned long flags;
		crtc->state->event = NULL;
		spin_lock_irqsave(&crtc->dev->event_lock, flags);
		if (drm_crtc_vblank_get(crtc) == 0)
			drm_crtc_arm_vblank_event(crtc, ev);
		else
			drm_crtc_send_vblank_event(crtc, ev);
		spin_unlock_irqrestore(&crtc->dev->event_lock, flags);
	}
}

static const struct drm_crtc_helper_funcs sim_crtc_helper = {
	.atomic_enable = sim_crtc_enable,
	.atomic_disable = sim_crtc_disable,
	.atomic_flush = sim_crtc_atomic_flush,
};

static int sim_enable_vblank(struct drm_crtc *crtc) { (void)crtc; return 0; }
static void sim_disable_vblank(struct drm_crtc *crtc) { (void)crtc; }

static const struct drm_crtc_funcs sim_crtc_funcs = {
	.reset = drm_atomic_helper_crtc_reset,
	.destroy = drm_crtc_cleanup,
	.set_config = drm_atomic_helper_set_config,
	.page_flip = drm_atomic_helper_page_flip,
	.atomic_duplicate_state = drm_atomic_helper_crtc_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_crtc_destroy_state,
	.enable_vblank = sim_enable_vblank,
	.disable_vblank = sim_disable_vblank,
};

static int sim_plane_atomic_check(struct drm_plane *p, struct drm_plane_state *st)
{
	struct drm_crtc_state *crtc_st;
	(void)p;
	if (!st->crtc)
		return 0;
	crtc_st = drm_atomic_get_crtc_state(st->state, st->crtc);
	if (IS_ERR(crtc_st))
		return PTR_ERR(crtc_st);
	/* Allow arbitrary scaling (e.g. 720p/480p video -> 360x640 screen) */
	return drm_atomic_helper_check_plane_state(st, crtc_st,
						   1, INT_MAX,
						   true, true);
}

static void sim_plane_atomic_update(struct drm_plane *p, struct drm_plane_state *old)
{
	(void)p; (void)old;
}

static bool sim_plane_format_mod_supported(struct drm_plane *plane, u32 format, u64 modifier)
{
	(void)plane;
	if (modifier == DRM_FORMAT_MOD_LINEAR)
		return true;
	if (format == DRM_FORMAT_NV12 && modifier == DRM_FORMAT_MOD_ALLWINNER_TILED)
		return true;
	return false;
}

static const struct drm_plane_helper_funcs sim_plane_helper = {
	.atomic_check = sim_plane_atomic_check,
	.atomic_update = sim_plane_atomic_update,
};

static const struct drm_plane_funcs sim_plane_funcs = {
	.update_plane = drm_atomic_helper_update_plane,
	.disable_plane = drm_atomic_helper_disable_plane,
	.destroy = drm_plane_cleanup,
	.reset = drm_atomic_helper_plane_reset,
	.atomic_duplicate_state = drm_atomic_helper_plane_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_plane_destroy_state,
	.format_mod_supported = sim_plane_format_mod_supported,
};

static int sim_conn_get_modes(struct drm_connector *conn)
{
	struct drm_display_mode *mode = drm_mode_create(conn->dev);
	if (!mode)
		return 0;
	mode->clock = 10000;
	mode->hdisplay = SIM_W;
	mode->hsync_start = SIM_W + 8;
	mode->hsync_end = SIM_W + 16;
	mode->htotal = SIM_W + 24;
	mode->vdisplay = SIM_H;
	mode->vsync_start = SIM_H + 8;
	mode->vsync_end = SIM_H + 16;
	mode->vtotal = SIM_H + 24;
	mode->type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED;
	drm_mode_set_name(mode);
	drm_mode_probed_add(conn, mode);
	return 1;
}

static const struct drm_connector_helper_funcs sim_conn_helper = {
	.get_modes = sim_conn_get_modes,
};

static const struct drm_connector_funcs sim_conn_funcs = {
	.fill_modes = drm_helper_probe_single_connector_modes,
	.destroy = drm_connector_cleanup,
	.reset = drm_atomic_helper_connector_reset,
	.atomic_duplicate_state = drm_atomic_helper_connector_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_connector_destroy_state,
};

static const struct drm_encoder_funcs sim_enc_funcs = {
	.destroy = drm_encoder_cleanup,
};

static const struct drm_mode_config_funcs sim_mode_funcs = {
	.fb_create = drm_gem_fb_create,
	.atomic_check = drm_atomic_helper_check,
	.atomic_commit = drm_atomic_helper_commit,
};

DEFINE_DRM_GEM_CMA_FOPS(sim_drm_fops);

static struct drm_driver sim_drm_driver = {
	.driver_features = DRIVER_GEM | DRIVER_MODESET | DRIVER_ATOMIC,
	.fops = &sim_drm_fops,
	.dumb_create = drm_gem_cma_dumb_create,
	.gem_free_object_unlocked = drm_gem_cma_free_object,
	.gem_vm_ops = &drm_gem_cma_vm_ops,
	.prime_handle_to_fd = drm_gem_prime_handle_to_fd,
	.prime_fd_to_handle = drm_gem_prime_fd_to_handle,
	.gem_prime_import_sg_table = drm_gem_cma_prime_import_sg_table_vmap,
	.name = "passport-sim-drm",
	.desc = "Passport QEMU virtual multi-plane DRM (NV12 + PRIME)",
	.date = "20261225",
	.major = 1,
	.minor = 1,
};

static ssize_t sim_pal_write(struct file *f, struct kobject *kobj,
			     struct bin_attribute *attr, char *buf,
			     loff_t off, size_t count)
{
	(void)f; (void)kobj; (void)attr;
	if (!g_sim || off < 0 || off >= (loff_t)sizeof(g_sim->palette))
		return -EINVAL;
	if (count > sizeof(g_sim->palette) - (size_t)off)
		count = sizeof(g_sim->palette) - (size_t)off;
	mutex_lock(&g_sim->comp_lock);
	memcpy(((u8 *)g_sim->palette) + off, buf, count);
	mutex_unlock(&g_sim->comp_lock);
	return (ssize_t)count;
}

static ssize_t sim_pal_read(struct file *f, struct kobject *kobj,
			    struct bin_attribute *attr, char *buf,
			    loff_t off, size_t count)
{
	(void)f; (void)kobj; (void)attr;
	if (!g_sim || off < 0 || off >= (loff_t)sizeof(g_sim->palette))
		return 0;
	if (count > sizeof(g_sim->palette) - (size_t)off)
		count = sizeof(g_sim->palette) - (size_t)off;
	mutex_lock(&g_sim->comp_lock);
	memcpy(buf, ((const u8 *)g_sim->palette) + off, count);
	mutex_unlock(&g_sim->comp_lock);
	return (ssize_t)count;
}

static struct bin_attribute sim_pal_attr = {
	.attr = { .name = "palette", .mode = 0644 },
	.size = sizeof(u32) * 256,
	.read = sim_pal_read,
	.write = sim_pal_write,
};

static int sim_bl_update(struct backlight_device *bd)
{
	if (g_sim) {
		g_sim->bl_brightness = bd->props.brightness;
		g_sim->bl_power = bd->props.power;
		wake_up_interruptible(&g_sim->fb_wait);
	}
	return 0;
}

static const struct backlight_ops sim_bl_ops = {
	.update_status = sim_bl_update,
};

static __poll_t sim_fb_poll(struct file *f, poll_table *wait)
{
	poll_wait(f, &g_sim->fb_wait, wait);
	return (g_sim->frame_seq != g_sim->read_seq) ? (EPOLLIN | EPOLLRDNORM) : 0;
}

static ssize_t sim_fb_read(struct file *f, char __user *buf, size_t count, loff_t *ppos)
{
	size_t n = min_t(size_t, count, SIM_FRAME_BYTES);
	(void)f; (void)ppos;
	mutex_lock(&g_sim->comp_lock);
	if (copy_to_user(buf, g_sim->comp_buf, n)) {
		mutex_unlock(&g_sim->comp_lock);
		return -EFAULT;
	}
	g_sim->read_seq = g_sim->frame_seq;
	mutex_unlock(&g_sim->comp_lock);
	return (ssize_t)n;
}

static const struct file_operations sim_fb_fops = {
	.owner = THIS_MODULE,
	.read = sim_fb_read,
	.poll = sim_fb_poll,
};

static struct miscdevice sim_fb_misc = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "passport_sim_fb",
	.fops = &sim_fb_fops,
};

static struct platform_device *sim_pdev;

static int __init sim_drm_init(void)
{
	struct backlight_properties bl_props = {0};
	int ret, i;

	sim_pdev = platform_device_register_simple("passport-sim-drm", -1, NULL, 0);
	if (IS_ERR(sim_pdev))
		return PTR_ERR(sim_pdev);

	g_sim = devm_kzalloc(&sim_pdev->dev, sizeof(*g_sim), GFP_KERNEL);
	if (!g_sim)
		return -ENOMEM;
	g_sim->comp_buf = vzalloc(SIM_FRAME_BYTES);
	g_sim->prev_buf = vzalloc(SIM_FRAME_BYTES);
	if (!g_sim->comp_buf || !g_sim->prev_buf)
		return -ENOMEM;
	mutex_init(&g_sim->comp_lock);
	init_waitqueue_head(&g_sim->fb_wait);
	INIT_WORK(&g_sim->scanout_work, sim_scanout_work_fn);
	hrtimer_init(&g_sim->vblank_timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	g_sim->vblank_timer.function = sim_vblank_cb;

	ret = drm_dev_init(&g_sim->drm, &sim_drm_driver, &sim_pdev->dev);
	if (ret)
		return ret;
	drm_mode_config_init(&g_sim->drm);
	g_sim->drm.mode_config.min_width = 16;
	g_sim->drm.mode_config.max_width = 2048;
	g_sim->drm.mode_config.min_height = 16;
	g_sim->drm.mode_config.max_height = 2048;
	g_sim->drm.mode_config.allow_fb_modifiers = true;
	g_sim->drm.mode_config.funcs = &sim_mode_funcs;

	for (i = 0; i < SIM_NUM_PLANES; i++) {
		enum drm_plane_type type = (i == 0) ? DRM_PLANE_TYPE_PRIMARY : DRM_PLANE_TYPE_OVERLAY;
		ret = drm_universal_plane_init(&g_sim->drm, &g_sim->planes[i], 1,
					       &sim_plane_funcs, sim_formats,
					       ARRAY_SIZE(sim_formats), sim_modifiers, type, NULL);
		if (ret)
			return ret;
		drm_plane_helper_add(&g_sim->planes[i], &sim_plane_helper);
		drm_plane_create_alpha_property(&g_sim->planes[i]);
		drm_plane_create_zpos_property(&g_sim->planes[i], i, 0, SIM_NUM_PLANES - 1);
	}

	ret = drm_crtc_init_with_planes(&g_sim->drm, &g_sim->crtc, &g_sim->planes[0],
					NULL, &sim_crtc_funcs, NULL);
	if (ret)
		return ret;
	drm_crtc_helper_add(&g_sim->crtc, &sim_crtc_helper);

	ret = drm_vblank_init(&g_sim->drm, 1);
	if (ret)
		return ret;
	g_sim->drm.irq_enabled = true;

	ret = drm_encoder_init(&g_sim->drm, &g_sim->encoder, &sim_enc_funcs,
			       DRM_MODE_ENCODER_VIRTUAL, NULL);
	if (ret)
		return ret;
	g_sim->encoder.possible_crtcs = 1;

	ret = drm_connector_init(&g_sim->drm, &g_sim->connector, &sim_conn_funcs,
				 DRM_MODE_CONNECTOR_VIRTUAL);
	if (ret)
		return ret;
	drm_connector_helper_add(&g_sim->connector, &sim_conn_helper);
	drm_connector_attach_encoder(&g_sim->connector, &g_sim->encoder);

	drm_mode_config_reset(&g_sim->drm);
	ret = drm_dev_register(&g_sim->drm, 0);
	if (ret)
		return ret;

	bl_props.type = BACKLIGHT_PLATFORM;
	bl_props.max_brightness = 9;
	bl_props.brightness = 7;
	bl_props.power = FB_BLANK_UNBLANK;
	g_sim->bl = backlight_device_register("backlight", &sim_pdev->dev, NULL,
					      &sim_bl_ops, &bl_props);

	g_sim->pal_kobj = kobject_create_and_add("debe_palette", kernel_kobj);
	if (g_sim->pal_kobj) {
		if (sysfs_create_bin_file(g_sim->pal_kobj, &sim_pal_attr))
			pr_warn("passport-sim-drm: failed to create debe_palette/palette\n");
	}

	ret = misc_register(&sim_fb_misc);
	pr_info("passport-sim-drm: registered 360x640 (3 planes + C8 palette + NV12/ST12 PRIME + backlight)\n");
	return ret;
}

static void __exit sim_drm_exit(void)
{
	misc_deregister(&sim_fb_misc);
	if (g_sim) {
		if (g_sim->pal_kobj) {
			sysfs_remove_bin_file(g_sim->pal_kobj, &sim_pal_attr);
			kobject_put(g_sim->pal_kobj);
			g_sim->pal_kobj = NULL;
		}
		WRITE_ONCE(g_sim->crtc_active, false);
		hrtimer_cancel(&g_sim->vblank_timer);
		cancel_work_sync(&g_sim->scanout_work);
		if (!IS_ERR_OR_NULL(g_sim->bl))
			backlight_device_unregister(g_sim->bl);
		drm_dev_unregister(&g_sim->drm);
		drm_mode_config_cleanup(&g_sim->drm);
		vfree(g_sim->comp_buf);
		vfree(g_sim->prev_buf);
	}
	platform_device_unregister(sim_pdev);
}

module_init(sim_drm_init);
module_exit(sim_drm_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Passport QEMU virtual multi-plane DRM (NV12/ST12 + PRIME + backlight)");
