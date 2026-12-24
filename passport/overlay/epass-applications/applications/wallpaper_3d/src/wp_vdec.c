#include "wp_vdec.h"

#include <errno.h>
#include <stdint.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "utils/log.h"
#include "vdec/h264_dpb.h"
#include "vdec/h264_parser.h"
#include "vdec/mp4_demux.h"
#include "vdec/nalu.h"
#include "vdec/rotate_v4l2.h"
#include "vdec/vdec_v4l2.h"

#define WP_VDEC_OUTPUT_BUF_SIZE (512 * 1024)
#define WP_VDEC_OUTPUT_BUF_COUNT 2
#define WP_VDEC_CAP_BUFS 4
#define WP_ROT_BUFS 4
#define WP_ROT_CW_ANGLE 90
#define WP_SCANOUT_YFLIP_DT_PATH \
    "/proc/device-tree/soc/display-backend@1e60000/srgn,scanout-yflip"

#define WP_UD_KIND_SLOT 0
#define WP_UD_KIND_ROT  1

struct wp_vdec {
    hal_display_t *drm;
    int screen_w;
    int screen_h;
    bool scanout_yflip;

    bool session_open;
    uint32_t session_gen;

    struct mp4_demux demux;
    struct h264_parser parser;
    struct h264_dpb dpb;
    struct vdec_ctx vdec;
    uint32_t fb_ids[VDEC_MAX_CAP_BUFS];
    uint32_t gem_handles[VDEC_MAX_CAP_BUFS];
    bool hold_slot[VDEC_MAX_CAP_BUFS];
    hal_display_queue_item_t slot_items[VDEC_MAX_CAP_BUFS];

    struct rot_ctx rot;
    bool rot_fd_open;
    bool rot_active;
    struct rot_ctx rot_pre;
    bool rot_pre_fd_open;
    bool rot_pre_active;
    uint32_t rot_fb_ids[ROT_MAX_CAP_BUFS];
    uint32_t rot_gems[ROT_MAX_CAP_BUFS];
    bool hold_rot[ROT_MAX_CAP_BUFS];
    hal_display_queue_item_t rot_items[ROT_MAX_CAP_BUFS];

    int dpb_capacity;
    int dpb_max_ref;
    int dpb_max_frame_num;
    int dpb_reorder;

    int frame_w;
    int frame_h;
    int display_w;
    int display_h;
    int cur_angle;
    int items_in_flight;
    unsigned int last_idx;
    bool has_displayed;
};

static inline void *encode_ud(uint32_t gen, int kind, int idx)
{
    return (void *)(uintptr_t)(((uintptr_t)gen << 9) |
                               ((uintptr_t)kind << 8) |
                               (uint32_t)(idx + 1));
}

static void reclaim_free_items(wp_vdec_t *v)
{
    hal_display_queue_item_t *item = NULL;
    while (hal_display_try_dequeue_free_item(v->drm, HAL_DISPLAY_LAYER_VIDEO, &item) == 0) {
        uintptr_t ud = (uintptr_t)item->userdata;
        int idx = (int)(ud & 0xff) - 1;
        int kind = (int)((ud >> 8) & 1);
        if (idx >= 0 && (ud >> 9) == v->session_gen) {
            if (kind == WP_UD_KIND_SLOT) {
                h264_dpb_set_on_screen(&v->dpb, idx, false);
                v->hold_slot[idx] = false;
            } else if (kind == WP_UD_KIND_ROT) {
                v->hold_rot[idx] = false;
            }
        }
        if (v->items_in_flight > 0)
            v->items_in_flight--;
    }
}

static void wait_offscreen_all(wp_vdec_t *v)
{
    for (int i = 0; i < 60 && v->items_in_flight > 0; i++) {
        reclaim_free_items(v);
        if (v->items_in_flight > 0)
            usleep(3 * 1000);
    }
}

static void apply_geometry(wp_vdec_t *v)
{
    int cw = v->display_w;
    int ch = v->display_h;
    if (v->cur_angle == 90 || v->cur_angle == 270) {
        cw = v->display_h;
        ch = v->display_w;
    }
    int dst_w = v->screen_w;
    int dst_h = (int)((int64_t)ch * v->screen_w / cw);
    if (dst_h > v->screen_h) {
        dst_h = v->screen_h;
        dst_w = (int)((int64_t)cw * v->screen_h / ch);
    }
    hal_display_set_layer_geometry(v->drm, HAL_DISPLAY_LAYER_VIDEO,
                                   (v->screen_w - dst_w) / 2,
                                   (v->screen_h - dst_h) / 2,
                                   cw, ch, dst_w, dst_h);
}

static inline bool rot_needed(const wp_vdec_t *v, int angle)
{
    return angle != 0 || v->scanout_yflip;
}

static void rot_teardown(wp_vdec_t *v)
{
    for (unsigned int i = 0; i < ROT_MAX_CAP_BUFS; i++) {
        if (v->rot_fb_ids[i]) {
            hal_display_rm_fb(v->drm, v->rot_fb_ids[i], v->rot_gems[i]);
            v->rot_fb_ids[i] = 0;
            v->rot_gems[i] = 0;
        }
    }
    if (v->rot_active) {
        rot_session_stop(&v->rot);
        v->rot_active = false;
    }
    if (v->rot_pre_active) {
        rot_session_stop(&v->rot_pre);
        v->rot_pre_active = false;
    }
    memset(v->hold_rot, 0, sizeof(v->hold_rot));
}

static int rot_setup(wp_vdec_t *v, int angle)
{
    unsigned int w = (unsigned int)v->display_w;
    unsigned int h = (unsigned int)v->display_h;
    bool vflip = v->scanout_yflip;
    int final_angle = angle;

    if (vflip && (angle == 90 || angle == 270)) {
        if (!v->rot_pre_fd_open) {
            if (rot_open(&v->rot_pre) < 0)
                return -1;
            v->rot_pre_fd_open = true;
        }
        if (rot_session_start(&v->rot_pre, angle, false, w, h, 1) < 0)
            return -1;
        v->rot_pre_active = true;
        w = v->rot_pre.cap_width;
        h = v->rot_pre.cap_height;
        final_angle = 0;
    }

    if (!v->rot_fd_open) {
        if (rot_open(&v->rot) < 0) {
            rot_teardown(v);
            return -1;
        }
        v->rot_fd_open = true;
    }

    if (rot_session_start(&v->rot, final_angle, vflip, w, h, WP_ROT_BUFS) < 0) {
        rot_teardown(v);
        return -1;
    }
    v->rot_active = true;

    for (unsigned int i = 0; i < v->rot.cap_count; i++) {
        if (hal_display_import_dmabuf_fb(v->drm,
                                         v->rot.cap[i].dmabuf_fd,
                                         v->rot.cap_width,
                                         v->rot.cap_height,
                                         v->rot.cap_bytesperline,
                                         v->rot.cap_uv_offset,
                                         &v->rot_fb_ids[i],
                                         &v->rot_gems[i]) < 0) {
            rot_teardown(v);
            return -1;
        }
    }
    memset(v->hold_rot, 0, sizeof(v->hold_rot));
    return 0;
}

static int parse_display_size(wp_vdec_t *v, const struct h264_sps *sps)
{
    unsigned int crop_ux = 1, crop_uy = 1;
    v->display_w = v->frame_w;
    v->display_h = v->frame_h;
    if (!sps->frame_cropping_flag)
        return 0;
    if (!sps->separate_colour_plane_flag) {
        if (sps->chroma_format_idc == 1 || sps->chroma_format_idc == 2)
            crop_ux = 2;
        if (sps->chroma_format_idc == 1)
            crop_uy = 2;
    }
    unsigned int cx = (sps->frame_crop_left_offset + sps->frame_crop_right_offset) * crop_ux;
    unsigned int cy = (sps->frame_crop_top_offset + sps->frame_crop_bottom_offset) * crop_uy;
    if (cx >= (unsigned int)v->frame_w || cy >= (unsigned int)v->frame_h)
        return -1;
    v->display_w -= (int)cx;
    v->display_h -= (int)cy;
    return 0;
}

static void reset_dpb_preserve_screen(wp_vdec_t *v)
{
    uint64_t ts_save = v->dpb.ts_counter;
    h264_dpb_init(&v->dpb, v->dpb_capacity, v->dpb_max_ref,
                  v->dpb_max_frame_num, v->dpb_reorder);
    v->dpb.ts_counter = ts_save;
    for (int i = 0; i < VDEC_MAX_CAP_BUFS; i++) {
        if (v->hold_slot[i]) {
            v->dpb.pics[i].used = true;
            v->dpb.pics[i].slot = i;
            v->dpb.pics[i].on_screen = true;
        }
    }
    v->parser.have_prev = false;
    v->parser.prev_poc_msb = 0;
    v->parser.prev_poc_lsb = 0;
    v->parser.prev_frame_num = 0;
    v->parser.prev_frame_num_offset = 0;
}

static int pick_free_rot(wp_vdec_t *v)
{
    for (int tries = 0; tries < 25; tries++) {
        reclaim_free_items(v);
        for (unsigned int i = 0; i < v->rot.cap_count; i++) {
            if (!v->hold_rot[i])
                return (int)i;
        }
        usleep(2 * 1000);
    }
    return -1;
}

int wp_vdec_init(wp_vdec_t **out_v, hal_display_t *drm,
                 int screen_w, int screen_h)
{
    wp_vdec_t *v = calloc(1, sizeof(*v));
    if (!v)
        return -1;
    v->drm = drm;
    v->screen_w = screen_w;
    v->screen_h = screen_h;
    v->scanout_yflip = (access(WP_SCANOUT_YFLIP_DT_PATH, F_OK) == 0);
    *out_v = v;
    return 0;
}

void wp_vdec_close(wp_vdec_t *v)
{
    if (!v || !v->session_open)
        return;

    hal_display_disable_layer_sync(v->drm, HAL_DISPLAY_LAYER_VIDEO);
    wait_offscreen_all(v);

    rot_teardown(v);
    for (unsigned int i = 0; i < v->vdec.cap_count; i++) {
        if (v->fb_ids[i]) {
            hal_display_rm_fb(v->drm, v->fb_ids[i], v->gem_handles[i]);
            v->fb_ids[i] = 0;
            v->gem_handles[i] = 0;
        }
    }
    vdec_close(&v->vdec);
    mp4_close(&v->demux);
    memset(v->hold_slot, 0, sizeof(v->hold_slot));
    v->items_in_flight = 0;
    v->has_displayed = false;
    v->session_open = false;
}

void wp_vdec_destroy(wp_vdec_t *v)
{
    if (!v)
        return;
    wp_vdec_close(v);
    if (v->rot_fd_open) {
        rot_close(&v->rot);
        v->rot_fd_open = false;
    }
    if (v->rot_pre_fd_open) {
        rot_close(&v->rot_pre);
        v->rot_pre_fd_open = false;
    }
    free(v);
}

int wp_vdec_open(wp_vdec_t *v, const char *mp4_path, int initial_angle, unsigned expected_frames)
{
    char video_path[32], media_path[32];
    const struct h264_sps *sps = NULL;

    wp_vdec_close(v);

    if (mp4_open(&v->demux, mp4_path) < 0) {
        log_error("wp_vdec: mp4_open failed: %s", mp4_path);
        return -1;
    }
    v->session_gen++;
    v->session_open = true;

    if (v->demux.codec != MP4_CODEC_H264 || v->demux.samples_count == 0 || v->demux.samples_count > INT_MAX) {
        log_error("wp_vdec: unsupported stream");
        goto err;
    }
    if (expected_frames) {
        if (v->demux.samples_count != expected_frames) goto err;
        for (unsigned i = 0; i < expected_frames; ++i)
            if (!v->demux.samples[i].sync) goto err;
    }
    if (v->demux.max_sample_size > WP_VDEC_OUTPUT_BUF_SIZE) {
        log_error("wp_vdec: frame size %u > %u", v->demux.max_sample_size, WP_VDEC_OUTPUT_BUF_SIZE);
        goto err;
    }

    h264_parser_init(&v->parser);
    if (h264_parser_parse_avcc(&v->parser, v->demux.extradata,
                               v->demux.extradata_size) < 0)
        goto err;
    for (unsigned int i = 0; i < 32 && !sps; i++)
        sps = h264_parser_get_sps(&v->parser, (int)i);
    if (!sps || !sps->frame_mbs_only_flag)
        goto err;

    v->frame_w = (int)((sps->pic_width_in_mbs_minus1 + 1) * 16);
    v->frame_h = (int)((sps->pic_height_in_map_units_minus1 + 1) * 16);
    if (parse_display_size(v, sps) < 0)
        goto err;

    unsigned int max_ref = sps->max_num_ref_frames ? sps->max_num_ref_frames : 1;
    unsigned int max_fn = 1u << (sps->log2_max_frame_num_minus4 + 4);

    if (vdec_find_device(video_path, sizeof(video_path),
                         media_path, sizeof(media_path)) < 0)
        goto err;
    if (vdec_open(&v->vdec, video_path, media_path,
                  (unsigned int)v->frame_w, (unsigned int)v->frame_h,
                  WP_VDEC_CAP_BUFS, WP_VDEC_OUTPUT_BUF_COUNT,
                  WP_VDEC_OUTPUT_BUF_SIZE) < 0)
        goto err;

    for (unsigned int i = 0; i < v->vdec.cap_count; i++) {
        if (hal_display_import_dmabuf_fb(v->drm,
                                         v->vdec.cap[i].dmabuf_fd,
                                         v->vdec.cap_width,
                                         v->vdec.cap_height,
                                         v->vdec.cap_bytesperline,
                                         v->vdec.cap_uv_offset,
                                         &v->fb_ids[i],
                                         &v->gem_handles[i]) < 0)
            goto err;
    }

    v->dpb_capacity = (int)v->vdec.cap_count;
    v->dpb_max_ref = (int)max_ref;
    v->dpb_max_frame_num = (int)max_fn;
    v->dpb_reorder = 0;
    h264_dpb_init(&v->dpb, v->dpb_capacity, v->dpb_max_ref, v->dpb_max_frame_num, 0);
    memset(v->hold_slot, 0, sizeof(v->hold_slot));

    int angle = initial_angle;
    if (angle < 0)
        angle = (v->display_w > v->display_h) ? WP_ROT_CW_ANGLE : 0;

    if (rot_needed(v, angle) && rot_setup(v, angle) < 0) {
        log_warn("wp_vdec: cedrus-rotate unavailable, fallback direct");
        angle = 0;
    }
    v->cur_angle = angle;
    apply_geometry(v);
    v->has_displayed = false;
    return 0;

err:
    wp_vdec_close(v);
    return -1;
}

int wp_vdec_show_frame(wp_vdec_t *v, unsigned int sample_idx)
{
    if (!v || !v->session_open || sample_idx >= v->demux.samples_count)
        return -1;
    if (v->has_displayed && sample_idx == v->last_idx)
        return 0;

    reclaim_free_items(v);
    reset_dpb_preserve_screen(v);

    const struct mp4_sample *sample = &v->demux.samples[sample_idx];
    const uint8_t *au = mp4_sample_data(&v->demux, sample_idx);
    if (!au)
        return -1;

    unsigned int cursor = 0;
    struct nalu n, vcl = {0};
    struct h264_slice_hdr hdr;
    struct h264_poc poc;
    struct vdec_h264_ctrls ctrl;
    bool have_hdr = false;

    while (nalu_next_length_prefixed(au, sample->size, v->demux.nal_length_size,
                                     &cursor, &n)) {
        unsigned int t = nalu_h264_type(&n);
        if (t == H264_NAL_SPS || t == H264_NAL_PPS) {
            h264_parser_parse_param_nal(&v->parser, &n);
        } else if (t == H264_NAL_SLICE || t == H264_NAL_IDR) {
            if (have_hdr)
                continue;
            if (h264_parser_parse_slice(&v->parser, &n, &hdr) < 0)
                return -1;
            h264_parser_compute_poc(&v->parser, &hdr, &poc);
            vcl = n;
            have_hdr = true;
        }
    }
    if (!have_hdr)
        return -1;
    if (h264_parser_fill_controls(&v->parser, &hdr, &poc, &ctrl) < 0)
        return -1;

    int slot = -1;
    uint64_t ts = 0;
    for (int retry = 0; retry < 25; retry++) {
        slot = h264_dpb_begin_frame(&v->dpb, &hdr, &poc, &ts, &ctrl);
        if (slot >= 0)
            break;
        usleep(2 * 1000);
        reclaim_free_items(v);
    }
    if (slot < 0)
        return -1;

    if (vdec_decode(&v->vdec, slot, ts, vcl.data, vcl.size, &ctrl) < 0) {
        h264_dpb_abort_frame(&v->dpb);
        return -1;
    }
    h264_dpb_end_frame(&v->dpb, &hdr);

    int out = h264_dpb_next_output(&v->dpb, true);
    if (out < 0)
        return -1;

    hal_display_queue_item_t *item = NULL;
    if (v->rot_active) {
        int rot_idx = pick_free_rot(v);
        if (rot_idx < 0) {
            h264_dpb_mark_displayed(&v->dpb, out);
            return -1;
        }
        int src_fd = v->vdec.cap[out].dmabuf_fd;
        int rc = 0;
        if (v->rot_pre_active) {
            rc = rot_run(&v->rot_pre, src_fd, 0);
            if (rc == 0)
                src_fd = v->rot_pre.cap[0].dmabuf_fd;
        }
        if (rc == 0)
            rc = rot_run(&v->rot, src_fd, rot_idx);
        h264_dpb_mark_displayed(&v->dpb, out);
        if (rc != 0)
            return -1;

        v->hold_rot[rot_idx] = true;
        item = &v->rot_items[rot_idx];
        memset(item, 0, sizeof(*item));
        item->type = HAL_DISPLAY_ITEM_FLIP_FB;
        item->fb_id = v->rot_fb_ids[rot_idx];
        item->userdata = encode_ud(v->session_gen, WP_UD_KIND_ROT, rot_idx);
        item->on_heap = false;
    } else {
        h264_dpb_set_on_screen(&v->dpb, out, true);
        h264_dpb_mark_displayed(&v->dpb, out);
        v->hold_slot[out] = true;
        item = &v->slot_items[out];
        memset(item, 0, sizeof(*item));
        item->type = HAL_DISPLAY_ITEM_FLIP_FB;
        item->fb_id = v->fb_ids[out];
        item->userdata = encode_ud(v->session_gen, WP_UD_KIND_SLOT, out);
        item->on_heap = false;
    }

    v->items_in_flight++;
    hal_display_enqueue_display_item(v->drm, HAL_DISPLAY_LAYER_VIDEO, item);
    v->last_idx = sample_idx;
    v->has_displayed = true;
    return 0;
}

int wp_vdec_set_rotation(wp_vdec_t *v, int angle)
{
    if (!v || !v->session_open)
        return -1;
    if (angle != 0 && angle != 90 && angle != 180 && angle != 270)
        return -1;
    if (angle == v->cur_angle)
        return 0;

    hal_display_disable_layer_sync(v->drm, HAL_DISPLAY_LAYER_VIDEO);
    wait_offscreen_all(v);
    rot_teardown(v);

    if (rot_needed(v, angle) && rot_setup(v, angle) < 0) {
        angle = 0;
    }
    v->cur_angle = angle;
    apply_geometry(v);
    v->has_displayed = false;
    return wp_vdec_show_frame(v, v->last_idx);
}

unsigned int wp_vdec_frame_count(const wp_vdec_t *v)
{
    return (v && v->session_open) ? v->demux.samples_count : 0;
}

int wp_vdec_width(const wp_vdec_t *v) { return v ? v->display_w : 0; }
int wp_vdec_height(const wp_vdec_t *v) { return v ? v->display_h : 0; }
int wp_vdec_angle(const wp_vdec_t *v) { return v ? v->cur_angle : 0; }
unsigned int wp_vdec_current_idx(const wp_vdec_t *v) { return v ? v->last_idx : 0; }
