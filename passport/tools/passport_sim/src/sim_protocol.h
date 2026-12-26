#pragma once

#include <math.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Shared wire protocol between QEMU guest agent and Windows desktop host.
 * Transport: 4 virtio-serial ports mapped to localhost TCP loopback sockets.
 * Frame header: [u32 magic][u16 type][u16 flags][u32 len][payload] (LE). */

#define EPAS_SIM_MAGIC 0x4D495350u /* "PSIM" */

#define EPAS_SIM_PORT_FB    17500u
#define EPAS_SIM_PORT_CTRL  17501u
#define EPAS_SIM_PORT_AUDIO 17502u
#define EPAS_SIM_PORT_IMU   17503u
#define EPAS_SIM_PORT_SERIAL 17504u
#define EPAS_SIM_PORT_VIDEO  17505u

#define EPAS_DISP_W 360
#define EPAS_DISP_H 640

/* Linux evdev KEY_* codes expected by hal_input.c & passport-screen.c */
#define EPAS_EV_KEY_0 11u /* PWR */
#define EPAS_EV_KEY_1  2u /* UP / PREV */
#define EPAS_EV_KEY_2  3u /* DOWN / NEXT */
#define EPAS_EV_KEY_3  4u /* ENTER / OK */
#define EPAS_EV_KEY_4  5u /* ESC / BACK */

typedef enum {
    SIM_MSG_FB_FRAME   = 0x0101,
    SIM_MSG_FB_RECT    = 0x0102, /* guest -> host dirty sub-rectangle update */
    SIM_MSG_CTRL_KEY   = 0x0201,
    SIM_MSG_CTRL_CMD   = 0x0202,
    SIM_MSG_AUDIO_FMT     = 0x0301,
    SIM_MSG_AUDIO_PCM     = 0x0302,
    SIM_MSG_AUDIO_CAP     = 0x0303, /* host -> guest captured mic PCM S16_LE */
    SIM_MSG_AUDIO_CAP_CTL = 0x0304, /* guest -> host capture start/stop + fmt */
    SIM_MSG_AUDIO_VOL     = 0x0305, /* guest -> host ALSA mixer volume (0..100) */
    SIM_MSG_IMU_SAMPLE    = 0x0401,
    SIM_MSG_VIDEO_CFG     = 0x0502,
    SIM_MSG_VIDEO_PKT     = 0x0503,
    SIM_MSG_VDEC_REQ      = 0x0510, /* guest -> host V4L2 stateless H.264 job */
    SIM_MSG_VDEC_FRAME    = 0x0511, /* host -> guest decoded linear NV12 frame for cap_slot */
    SIM_MSG_VDEC_DONE     = 0x0512, /* host -> guest job completion ack */
    SIM_MSG_VDEC_RESET    = 0x0513, /* guest -> host reset H.264 session DPB */
    SIM_MSG_STATUS        = 0x0501,
} sim_msg_type_t;

typedef enum {
    SIM_CMD_SYNC_SD = 1,
    SIM_CMD_REBOOT  = 2,
    SIM_CMD_POWEROFF = 3,
    SIM_CMD_FEL_TOGGLE = 4,
} sim_ctrl_cmd_t;

#pragma pack(push, 1)
typedef struct {
    uint32_t magic;
    uint16_t type;
    uint16_t flags;
    uint32_t len;
} sim_pkt_hdr_t;

typedef struct {
    uint32_t seq;
    uint16_t w;
    uint16_t h;
    uint8_t  bl_power; /* 0 = on, 4 = off */
    uint8_t  fmt;      /* 0 = XRGB8888, 1 = RGB565 */
    uint16_t reserved;
} sim_fb_hdr_t;

typedef struct {
    uint32_t seq;
    uint16_t x;
    uint16_t y;
    uint16_t w;
    uint16_t h;
    uint8_t  bl_power;
    uint8_t  fmt;
    uint16_t reserved;
} sim_fb_rect_hdr_t;

typedef struct {
    uint16_t key_code;
    uint8_t  value;    /* 0 = release, 1 = press */
    uint8_t  reserved;
    uint32_t host_ts_ms;
} sim_key_pkt_t;

typedef struct {
    uint32_t cmd;
    uint32_t arg;
} sim_cmd_pkt_t;

typedef struct {
    uint32_t sample_rate;
    uint16_t channels;
    uint16_t bits; /* 16 = S16_LE */
} sim_audio_fmt_t;

typedef struct {
    uint32_t active; /* 1 = capture running, 0 = stopped */
    uint32_t sample_rate;
    uint16_t channels;
    uint16_t bits;
} sim_audio_cap_ctl_t;

typedef struct {
    uint32_t msg_type;       /* 1=REQ, 2=FRAME, 3=DONE, 4=RESET (matches passport_sim_vdec.c) */
    uint32_t session_id;     /* monotonic V4L2 context / stream session */
    uint32_t seq;
    uint32_t cap_slot;
    uint32_t coded_w;
    uint32_t coded_h;
    uint32_t bpl;
    uint32_t align_h;
    uint64_t ts_ns;
    uint32_t nal_size;
    uint32_t ctrl_blob_size;
} sim_vdec_req_hdr_t;

typedef struct {
    uint32_t msg_type;       /* 2=FRAME, 3=DONE */
    uint32_t session_id;     /* matches request session_id */
    uint32_t seq_or_slot;
    uint32_t status_or_w;
    uint32_t h;
    uint32_t bpl;
    uint32_t data_len;
} sim_vdec_reply_hdr_t;

typedef struct {
    uint32_t msg_type;       /* 4=RESET */
    uint32_t session_id;
} sim_vdec_reset_pkt_t;

typedef struct {
    uint32_t active;   /* 1 = plane visible, 0 = hidden */
    int32_t  dst_x, dst_y, dst_w, dst_h;
    uint32_t src_w, src_h;
    uint32_t codec;    /* 1 = H.264 Annex-B, 2 = host-decoded path */
    char     path[256];
} sim_video_cfg_t;

typedef struct {
    int16_t ax, ay, az;
    int16_t gx, gy, gz;
    uint32_t dt_us; /* elapsed interval represented by (gx, gy, gz) for angle conservation */
} sim_imu_pkt_t;
#pragma pack(pop)

/* LSM6DS3TR-C default scales matching passport kernel driver:
 * accel: ±2g -> 0.061 mg/LSB = 0.00059820565 m/s^2 per LSB
 * gyro:  ±2000 dps -> 70 mdps/LSB = 0.00122173048 rad/s per LSB */
#define EPAS_ACCEL_SCALE_MS2 (0.00059820565f)
#define EPAS_GYRO_SCALE_RADS (0.00122173048f)

typedef struct { float x, y, z; } sim_vec3_t;

/* Exact inverse of applications/common/epass_motion/attitude.h sensor_to_board:
 * sensor_to_board(s) = (-s.y, s.x, s.z)
 * board_to_sensor(b) = ( b.y, -b.x, b.z) */
static inline sim_vec3_t sim_sensor_to_board(sim_vec3_t s)
{
    sim_vec3_t b = { -s.y, s.x, s.z };
    return b;
}

static inline sim_vec3_t sim_board_to_sensor(sim_vec3_t b)
{
    sim_vec3_t s = { b.y, -b.x, b.z };
    return s;
}

#ifdef __cplusplus
}
#endif
