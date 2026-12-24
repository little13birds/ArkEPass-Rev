#include "scene.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const uint32_t axis_color[] = {0xffff626eu, 0xff50da9au, 0xff62b5ffu};
static const uint32_t hidden_color[] = {0xff69404fu, 0xff315f55u, 0xff385777u};
static const uint32_t text = 0xffe7eff7u;
static const uint32_t muted = 0xff92aabb;

typedef struct { int x, y; } point_t;

static vec3_t camera_view(vec3_t p)
{
    /* Face-on view: zero initial tilt when orientation is identity. */
    return p;
}

static point_t project(vec3_t p)
{
    float zoom = 438.0f / (5.0f - p.z);
    return (point_t){180 + (int)lroundf(zoom*p.x), 306 - (int)lroundf(zoom*p.y)};
}

static void line(game_framebuffer_t *fb, point_t a, point_t b, uint32_t color, bool front)
{
    int x0 = game_logical_x(fb, a.x);
    int y0 = game_logical_y(fb, a.y);
    int x1 = game_logical_x(fb, b.x);
    int y1 = game_logical_y(fb, b.y);
    game_draw_line_px(fb, x0, y0, x1, y1, color);
    if (front) {
        /* Thicken along the shorter component, including vertical edges. */
        if (abs(x1 - x0) > abs(y1 - y0))
            game_draw_line_px(fb, x0, y0 + 1, x1, y1 + 1, color);
        else
            game_draw_line_px(fb, x0 + 1, y0, x1 + 1, y1, color);
    }
}

static void draw_cube(game_framebuffer_t *fb, quat_t orientation)
{
    float normal_z[3];
    const vec3_t axes[] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (unsigned axis = 0; axis < 3; ++axis)
        normal_z[axis] = camera_view(quat_rotate(orientation, axes[axis])).z;

    point_t point[8];
    for (unsigned v = 0; v < 8; ++v) {
        vec3_t corner = {v & 1 ? 1 : -1, v & 2 ? 1 : -1, v & 4 ? 1 : -1};
        point[v] = project(camera_view(quat_rotate(orientation, corner)));
    }

    /* Draw the dim edges first. An edge borders a front face if n·eye > 1. */
    for (unsigned pass = 0; pass < 2; ++pass) {
        for (unsigned axis = 0; axis < 3; ++axis) {
            unsigned bit = 1u << axis;
            unsigned face_a = (axis + 1) % 3;
            unsigned face_b = (axis + 2) % 3;
            for (unsigned v = 0; v < 8; ++v) {
                if (v & bit)
                    continue;
                float sign_a = v & (1u << face_a) ? 1.0f : -1.0f;
                float sign_b = v & (1u << face_b) ? 1.0f : -1.0f;
                bool front = sign_a*normal_z[face_a] > 0.2f ||
                             sign_b*normal_z[face_b] > 0.2f;
                if (front == (pass != 0))
                    line(fb, point[v], point[v | bit],
                         front ? axis_color[axis] : hidden_color[axis], front);
            }
        }
    }
}

static void centered(game_framebuffer_t *fb, int y, const char *label, int size, uint32_t color)
{
    int x = (GAME_LOGICAL_WIDTH - (int)strlen(label)*6*size) / 2;
    game_draw_text(fb, x, y, label, size, color);
}

static void draw_debug_vector(game_framebuffer_t *fb, int y, const char *title,
                              vec3_t values, float scale)
{
    game_draw_text(fb, 24, y, title, 2, muted);
    const float value[] = {values.x, values.y, values.z};
    for (unsigned axis = 0; axis < 3; ++axis) {
        char row[24];
        snprintf(row, sizeof(row), "%c%+.3f", "XYZ"[axis], (double)value[axis] * scale);
        game_draw_text(fb, 24 + (int)axis * 108, y + 24, row, 2, axis_color[axis]);
    }
}

static void draw_debug(game_framebuffer_t *fb, const attitude_t *attitude, const imu_view_t *view)
{
    const float deg = 57.2957795f;
    char row[40];
    game_draw_text(fb, 24, 36, "IMU DEBUG", 4, text);
    if (!view->online) {
        game_draw_text(fb, 24, 96, "IMU OFFLINE", 2, axis_color[0]);
    } else {
        const char *source = view->demo ? "DEMO" : view->legacy ? "IIO SYSFS" : "IIO MOTION";
        game_draw_text(fb, 24, 93, source, 2, muted);
        snprintf(row, sizeof(row), "CAL SAMPLES %u/%u", attitude->still_samples,
                 (unsigned)IMU_CALIBRATION_SAMPLES);
        game_draw_text(fb, 24, 127, view->calibration_skipped ? "CAL SKIPPED" : row, 2, text);
        draw_debug_vector(fb, 194, "ACCEL M/S2", view->accel, 1.0f);
        draw_debug_vector(fb, 260, "RAW GYRO DEG/S", view->gyro, deg);
        if (view->debug_samples) {
            float n = (float)view->debug_samples;
            vec3_t mean = {view->gyro_sum.x / n, view->gyro_sum.y / n,
                           view->gyro_sum.z / n};
            draw_debug_vector(fb, 326, "CAL BIAS DEG/S", attitude->bias, deg);
            draw_debug_vector(fb, 392, "MEAN AFTER BIAS DEG/S", mean, deg);
            draw_debug_vector(fb, 458, "ATTITUDE CHANGE DEG", view->drift, deg);
            snprintf(row, sizeof(row), "WINDOW %.1FS  N=%u", (double)view->debug_seconds,
                     view->debug_samples);
            game_draw_text(fb, 24, 533, row, 2, text);
            game_draw_text(fb, 24, 564, "KEEP STILL TO MEASURE DRIFT", 2, muted);
        }
    }
    centered(fb, 612, "4 BACK", 2, text);
}

static void draw_meter(game_framebuffer_t *fb, const imu_view_t *v)
{
    vec3_t t = v->tilt;
    uint32_t ink = t.z < 0.5f ? axis_color[1] : axis_color[2];
    char label[48];
    centered(fb, 91, v->locked ? "HOLD" : v->relative ? "RELATIVE" : "LIVE", 2, ink);
    if (v->tool == 1) {
        for (int r = 36; r <= 144; r += 36) {
            point_t last = {180 + r, 288};
            for (int i = 1; i <= 72; ++i) {
                float a = i * 0.08726646f;
                point_t p = {180 + lroundf(r*cosf(a)), 288 + lroundf(r*sinf(a))};
                line(fb, last, p, 0xff384c61, false);
                last = p;
            }
        }
        game_draw_rect(fb, 36, 288, 289, 1, muted);
        game_draw_rect(fb, 180, 144, 1, 289, muted);
        float k = 130 / fmaxf(15, hypotf(t.x, t.y));
        int x = 180 + lroundf(t.x*k), y = 288 - lroundf(t.y*k);
        if (t.z > 90)
            centered(fb, 250, "FACE DOWN", 2, axis_color[0]);
        else
            for (int i = -12; i <= 12; ++i) {
                int w = (int)sqrtf(144 - i*i);
                game_draw_rect(fb, x-w, y+i, 2*w+1, 1, ink);
            }
    } else {
        centered(fb, 182, "TILT  DEG", 2, muted);
        snprintf(label, sizeof label, "%.1f", (double)t.z);
        centered(fb, 241, label, 7, ink);
        for (int i = 0; i <= 36; ++i)
            game_draw_rect(fb, 36+i*8, 365, 2, i%9 ? 10 : 24, muted);
        game_draw_rect(fb, 34+(int)(t.z*1.6f), 351, 5, 44, ink);
    }
    snprintf(label, sizeof label, "X %+.1f   Y %+.1f", (double)t.x, (double)t.y);
    centered(fb, 462, label, 2, text);
    centered(fb, 508, v->relative ? "RELATIVE ZERO" : "GRAVITY", 2, muted);
    centered(fb, 554, v->locked ? "3 RESUME" : "3 HOLD", 2, text);
    centered(fb, 578, v->relative ? "HOLD3 RESET" : "HOLD3 ZERO", 2, text);
    centered(fb, 608, "1/2 TOOL    4 EXIT", 2, muted);
}

void imu_draw_scene(game_framebuffer_t *fb, const attitude_t *attitude,
                    const imu_view_t *view)
{
    const uint32_t background = 0xff101720u;
    const uint32_t panel = 0xff192633u;
    const uint32_t border = 0xff344c5fu;
    game_draw_fill(fb, background);
    if (view->show_data) {
        draw_debug(fb, attitude, view);
        return;
    }
    centered(fb, 41, view->tool == 1 ? "LEVEL" : view->tool == 2 ? "INCLINE" : "IMU CUBE", 4, text);
    if (view->tool && view->online && attitude->ready) {
        draw_meter(fb, view);
        return;
    }
    const char *online = view->demo ? "SIMULATED INPUT"
                                    : view->online ? "IMU ONLINE" : "IMU OFFLINE";
    game_draw_text(fb, 24, 91, online, 2, view->online ? axis_color[1] : axis_color[0]);
    if (view->online && view->legacy)
        game_draw_text(fb, 227, 96, "LEGACY IIO", 1, muted);

    game_draw_rect(fb, 18, 130, 324, 350, border);
    game_draw_rect(fb, 19, 131, 322, 348, panel);
    quat_t orientation = attitude_relative(attitude);
    if (view->observer_mode)
        orientation = quat_conjugate(orientation);
    draw_cube(fb, orientation);

    for (unsigned i = 0; i < 3; ++i) {
        int x = 106 + (int)i*64;
        char label[] = {"XYZ"[i], '\0'};
        game_draw_rect(fb, x, 504, 12, 12, axis_color[i]);
        game_draw_text(fb, x + 19, 503, label, 2, text);
    }

    if (!view->online) {
        centered(fb, 532, "WAITING FOR IIO", 2, muted);
    } else if (!attitude->ready) {
        char progress[28];
        snprintf(progress, sizeof(progress), "HOLD STILL %u/%u", attitude->still_samples,
                 (unsigned)IMU_CALIBRATION_SAMPLES);
        const char *status = attitude->calibration == IMU_CAL_ACCEL_OUT_OF_RANGE ? "ACCEL NOT NEAR 1G"
            : attitude->calibration == IMU_CAL_TOO_MUCH_ROTATION ? "GYRO MOVING" : progress;
        centered(fb, 532, status, 2, muted);
        centered(fb, 618, "3 OR 4 SKIP CAL", 2, text);
        return;
    } else {
        const char *status = view->demo ? "DEMO" : view->calibration_skipped ? "TRACKING  CAL SKIPPED" : "TRACKING";
        centered(fb, 532, status, 2, axis_color[1]);
    }
    centered(fb, 554, view->observer_mode ? "MODE: OBSERVER" : "MODE: CUBE SELF",
             2, view->observer_mode ? axis_color[2] : axis_color[1]);
    char rec_status[32];
    snprintf(rec_status, sizeof(rec_status), "AUTO REC %s  %.1fX",
             view->auto_recenter ? "ON" : "OFF", (double)view->recenter_speed);
    centered(fb, 576, rec_status, 2, view->auto_recenter ? axis_color[1] : muted);
    centered(fb, 598, "1/2 TOOL   HOLD +/- SPD", 2, text);
    centered(fb, 618, "3 REC  HOLD3 MODE  4 EXIT", 2, text);
}
