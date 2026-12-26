#include "attitude.h"
#include "epass_imu_cursor.h"
#include "iv_gesture.h"
#include "iv_view.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

#ifdef _WIN32
#define SIM_API __declspec(dllexport)
#else
#define SIM_API
#endif

typedef struct {
    int mode;            /* 0 = VIEW, 1 = CURSOR */
    int cursor_visible;
    int cursor_state;
    int cursor_x;
    int cursor_y;
    uint32_t cursor_color;
    int cursor_arm;
    int cursor_dot;

    int drag_kind;
    int anchor_x, anchor_y;
    int show_box;
    int hint_action;

    int img_x, img_y, img_w, img_h;
    int rot_deg;
    float zoom;
    float abs_scale;

    float tilt_x_deg, tilt_y_deg;
    float gyro_dps;
} sim_state_t;

static struct {
    int width, height;
    int mode; /* 0 = VIEW, 1 = CURSOR */
    attitude_t att;
    epass_imu_cursor_t cursor;
    iv_view_t view;
    iv_gesture_t gesture;
    float last_tilt_x, last_tilt_y, last_gyro_dps;
    int last_event_action;
} g_sim;

SIM_API void sim_init(int width, int height)
{
    memset(&g_sim, 0, sizeof(g_sim));
    g_sim.width = width > 0 ? width : 360;
    g_sim.height = height > 0 ? height : 640;
    g_sim.mode = 0;
    iv_view_init(&g_sim.view, g_sim.width, g_sim.height);
    iv_gesture_init(&g_sim.gesture);
    epass_imu_cursor_config_t cfg;
    epass_imu_cursor_default_config(&cfg, g_sim.width, g_sim.height);
    epass_imu_cursor_init(&g_sim.cursor, &cfg);
    attitude_init_with_bias(&g_sim.att, (vec3_t){0, 0, 0}, (vec3_t){0, 0, 9.80665f});
}

SIM_API void sim_set_image(int img_w, int img_h)
{
    iv_view_set_image(&g_sim.view, img_w, img_h);
    iv_gesture_cancel(&g_sim.gesture);
}

SIM_API void sim_reset_pose(void)
{
    attitude_init_with_bias(&g_sim.att, (vec3_t){0, 0, 0}, (vec3_t){0, 0, 9.80665f});
    epass_imu_cursor_config_t cfg = g_sim.cursor.cfg;
    bool was_on = g_sim.cursor.enabled;
    epass_imu_cursor_init(&g_sim.cursor, &cfg);
    epass_imu_cursor_set_enabled(&g_sim.cursor, was_on);
    if (was_on) {
        g_sim.cursor.visible = true;
        g_sim.cursor.state = IMU_CURSOR_ACTIVE;
    }
}

/*
 * Feed synthetic IMU sensor samples (accel m/s^2, gyro rad/s in board frame)
 * directly through the exact firmware attitude fusion + crosshair cursor logic.
 */
SIM_API void sim_step_imu(float ax, float ay, float az,
                          float gx, float gy, float gz,
                          float dt_s, uint32_t now_ms)
{
    vec3_t accel = {ax, ay, az};
    vec3_t gyro = {gx, gy, gz};
    attitude_update(&g_sim.att, accel, gyro, dt_s);
    vec3_t tilt = attitude_tilt(attitude_relative(&g_sim.att));
    float gyro_dps = sqrtf(gx * gx + gy * gy + gz * gz) * 57.29577951f;
    g_sim.last_tilt_x = tilt.x;
    g_sim.last_tilt_y = tilt.y;
    g_sim.last_gyro_dps = gyro_dps;

    if (g_sim.mode != 1)
        return;

    epass_imu_cursor_update(&g_sim.cursor, tilt.y, -tilt.x, gyro_dps, dt_s, now_ms);
    if (g_sim.gesture.drag != IV_DRAG_NONE) {
        iv_gesture_result_t r = iv_gesture_move(&g_sim.gesture, g_sim.cursor.x, g_sim.cursor.y);
        if (r.action == IV_ACT_PAN && (r.pan_dx || r.pan_dy))
            iv_view_pan(&g_sim.view, (float)r.pan_dx, (float)r.pan_dy);
    }
}

static void enter_cursor(uint32_t now_ms)
{
    g_sim.mode = 1;
    attitude_recenter(&g_sim.att);
    epass_imu_cursor_config_t cfg = g_sim.cursor.cfg;
    epass_imu_cursor_init(&g_sim.cursor, &cfg);
    epass_imu_cursor_set_enabled(&g_sim.cursor, true);
    g_sim.cursor.visible = true;
    g_sim.cursor.state = IMU_CURSOR_ACTIVE;
    g_sim.cursor.last_move_ms = now_ms;
}

static void exit_cursor(void)
{
    iv_gesture_cancel(&g_sim.gesture);
    g_sim.mode = 0;
    epass_imu_cursor_set_enabled(&g_sim.cursor, false);
}

/* key: 1=KEY1(Left/Zoom), 2=KEY2(Right/Quick), 3=KEY3(Middle/Pan/Enter), 4=KEY4(Back) */
SIM_API int sim_key_event(int key, int pressed, uint32_t now_ms)
{
    g_sim.last_event_action = IV_ACT_NONE;
    if (g_sim.mode == 0) {
        if (pressed && key == 3) {
            enter_cursor(now_ms);
            return 100; /* entered cursor mode */
        }
        if (pressed && key == 1) return IV_ACT_PREV_IMG;
        if (pressed && key == 2) return IV_ACT_NEXT_IMG;
        if (pressed && key == 4) return 102; /* back/exit requested */
        return IV_ACT_NONE;
    }

    if (key == 4 && pressed) {
        exit_cursor();
        return 101; /* exited cursor mode */
    }
    iv_drag_kind_t kind = key == 1 ? IV_DRAG_ZOOM
                        : key == 2 ? IV_DRAG_QUICK
                        : key == 3 ? IV_DRAG_PAN
                        : IV_DRAG_NONE;
    if (kind == IV_DRAG_NONE)
        return IV_ACT_NONE;

    if (pressed) {
        iv_gesture_begin(&g_sim.gesture, kind, g_sim.cursor.x, g_sim.cursor.y);
        if (kind == IV_DRAG_PAN) {
            g_sim.cursor.state = IMU_CURSOR_KEY_HOLD;
            g_sim.cursor.visible = true;
            g_sim.cursor.last_move_ms = now_ms;
        }
        return IV_ACT_NONE;
    }

    if (g_sim.gesture.drag != kind)
        return IV_ACT_NONE;
    iv_gesture_result_t r = iv_gesture_end(&g_sim.gesture, g_sim.cursor.x, g_sim.cursor.y);
    if (kind == IV_DRAG_PAN) {
        g_sim.cursor.state = IMU_CURSOR_ACTIVE;
        g_sim.cursor.last_move_ms = now_ms;
    }
    switch (r.action) {
    case IV_ACT_BOX_ZOOM:    (void)iv_view_zoom_box(&g_sim.view, r.x0, r.y0, r.x1, r.y1); break;
    case IV_ACT_FIT:         iv_view_fit(&g_sim.view); break;
    case IV_ACT_ZOOM_IN:     iv_view_zoom_at(&g_sim.view, 1.5f, (float)r.x0, (float)r.y0); break;
    case IV_ACT_ZOOM_OUT:    iv_view_zoom_at(&g_sim.view, 1.0f / 1.5f, (float)r.x0, (float)r.y0); break;
    case IV_ACT_ROTATE_CW:   iv_view_rotate_cw(&g_sim.view); break;
    case IV_ACT_TOGGLE_1TO1: iv_view_toggle_1to1(&g_sim.view, (float)r.x0, (float)r.y0); break;
    default: break;
    }
    g_sim.last_event_action = (int)r.action;
    return (int)r.action;
}

SIM_API void sim_get_state(sim_state_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->mode = g_sim.mode;
    out->cursor_visible = g_sim.cursor.visible ? 1 : 0;
    out->cursor_state = (int)g_sim.cursor.state;
    out->cursor_x = g_sim.cursor.x;
    out->cursor_y = g_sim.cursor.y;
    out->cursor_color = epass_imu_cursor_color(g_sim.cursor.state);
    out->cursor_arm = epass_imu_cursor_arm_len(g_sim.cursor.state);
    out->cursor_dot = epass_imu_cursor_has_center_dot(g_sim.cursor.state) ? 1 : 0;
    out->drag_kind = (int)g_sim.gesture.drag;
    out->anchor_x = g_sim.gesture.anchor_x;
    out->anchor_y = g_sim.gesture.anchor_y;
    out->show_box = iv_gesture_show_box(&g_sim.gesture) ? 1 : 0;
    out->hint_action = (int)iv_gesture_preview(&g_sim.gesture);
    iv_view_screen_rect(&g_sim.view, &out->img_x, &out->img_y, &out->img_w, &out->img_h);
    out->rot_deg = g_sim.view.rot_deg;
    out->zoom = g_sim.view.zoom;
    out->abs_scale = iv_view_abs_scale(&g_sim.view);
    out->tilt_x_deg = g_sim.last_tilt_x;
    out->tilt_y_deg = g_sim.last_tilt_y;
    out->gyro_dps = g_sim.last_gyro_dps;
}

SIM_API const char *sim_action_label(int action, int zh)
{
    return iv_gesture_action_label((iv_gesture_action_t)action, zh != 0);
}
