#include <string.h>
#include "epass_storage.h"
#include "epass_game.h"
#include "scene.h"
#include "sensor.h"

#include <signal.h>
#include <stdio.h>

enum {
    FRAME_INTERVAL_MS = 33, DEBUG_REFRESH_MS = 200, RETRY_INTERVAL_MS = 1500,
    KEY3_LONG_MS = 450, KEY4_LONG_MS = 500,
};

static const float RECENTER_SPEEDS[] = {0.2f, 0.4f, 0.6f, 0.8f, 1.0f, 1.5f, 2.5f, 4.0f};
enum { RECENTER_SPEED_COUNT = sizeof(RECENTER_SPEEDS) / sizeof(RECENTER_SPEEDS[0]), RECENTER_DEFAULT_IDX = 0 };

static volatile sig_atomic_t running = 1;

typedef struct {
    game_platform_t platform;
    imu_sensor_t sensor;
    attitude_t attitude;
    imu_view_t view;
    size_t recenter_speed_idx;
    uint64_t next_frame;
    uint64_t next_probe;
    uint64_t previous_sample;
    uint64_t last_recenter_ms;
    uint64_t back_down_ms;
    bool back_was_down;
    bool back_long_fired;
    bool skip_key_held;
    uint64_t debug_next_draw;
    uint64_t debug_since;
    quat_t debug_orientation, reference;
    uint64_t ok_down_ms;
    bool arrow_down[2], arrow_repeat[2];
    bool ok_was_down;
    bool ok_long_fired;
} app_t;



static void stop_running(int signal_number)
{
    (void)signal_number;
    running = 0;
}

static void sample_imu(app_t *app, uint64_t now)
{
    if (!app->view.online) {
        if (now < app->next_probe)
            return;
        app->next_probe = now + RETRY_INTERVAL_MS;
        if (!imu_sensor_open(&app->sensor))
            return;
        attitude_reset(&app->attitude);
        app->view.calibration_skipped = false;
        app->view.relative = app->view.locked = false;
        app->previous_sample = 0;
        app->view.debug_samples = 0;
    }

    vec3_t accel, gyro;
    uint64_t begin = game_monotonic_ms();
    if (!imu_sensor_read(&app->sensor, &accel, &gyro)) {
        imu_sensor_close(&app->sensor);
        app->view.online = false;
        app->next_probe = now + RETRY_INTERVAL_MS;
        return;
    }

    uint64_t sample = begin + (game_monotonic_ms() - begin) / 2;
    bool first_sample = app->previous_sample == 0;
    float dt = first_sample ? 0.0f : (float)(sample - app->previous_sample) / 1000.0f;
    app->previous_sample = sample;
    vec3_t board_accel = sensor_to_board(accel);
    vec3_t board_gyro = sensor_to_board(gyro);
    app->view.online = true;
    app->view.demo = app->sensor.demo;
    app->view.legacy = !app->sensor.demo && app->sensor.motion_fd < 0;
    app->view.accel = board_accel;
    app->view.gyro = board_gyro;
    attitude_update(&app->attitude, board_accel, board_gyro, dt);
    if (app->view.show_data && app->attitude.ready) {
        if (!app->view.debug_samples) {
            app->debug_orientation = app->attitude.rotation;
            app->debug_since = sample;
            app->view.gyro_sum = (vec3_t){0};
        }
        ++app->view.debug_samples;
        app->view.debug_seconds = (float)(sample - app->debug_since) / 1000.0f;
        app->view.gyro_sum.x += board_gyro.x - app->attitude.bias.x;
        app->view.gyro_sum.y += board_gyro.y - app->attitude.bias.y;
        app->view.gyro_sum.z += board_gyro.z - app->attitude.bias.z;
    }
}

static void short_ok(app_t *app)
{
    if (!app->view.tool)
        app->view.auto_recenter = !app->view.auto_recenter;
    else if (app->view.online && app->attitude.ready)
        app->view.locked = !app->view.locked;
}

static bool process_imu_keys(app_t *app, uint64_t now)
{
    game_input_update(&app->platform);
    bool back_down = game_key_down(&app->platform, GAME_KEY_BACK);
    bool back_pressed = game_key_pressed(&app->platform, GAME_KEY_BACK);
    bool ok_down = game_key_down(&app->platform, GAME_KEY_OK);
    bool ok_pressed = game_key_pressed(&app->platform, GAME_KEY_OK);
    if (app->skip_key_held) {
        app->skip_key_held = back_down || ok_down;
        return true;
    }
    if (app->view.online && !app->attitude.ready && (back_pressed || ok_pressed)) {
        attitude_start_uncalibrated(&app->attitude, app->view.accel);
        app->view.calibration_skipped = true;
        app->skip_key_held = back_down || ok_down;
        app->back_was_down = app->ok_was_down = false;
        return true;
    }
    if (back_down && !app->back_was_down) {
        app->back_was_down = true;
        app->back_down_ms = now;
        app->back_long_fired = false;
    }
    if (app->back_was_down && !app->back_long_fired && now - app->back_down_ms >= KEY4_LONG_MS) {
        app->back_long_fired = true;
        if (!app->view.show_data) {
            app->view.show_data = true;
            app->view.debug_samples = 0;
            app->debug_next_draw = 0;
            app->ok_was_down = false;
        }
    }
    if (!back_down && (app->back_was_down || back_pressed)) {
        bool short_press = !app->back_was_down || !app->back_long_fired;
        app->back_was_down = false;
        if (short_press) {
            if (!app->view.show_data)
                return false;
            app->view.show_data = false;
        }
    }
    if (app->view.show_data)
        return true;
    for (int i = 0; i < 2; ++i) {
        int key = i ? GAME_KEY_DOWN : GAME_KEY_UP;
        if (game_key_pressed(&app->platform, key)) {
            app->arrow_down[i] = true;
            app->arrow_repeat[i] = false;
        }
        if (!app->arrow_down[i])
            continue;
        if (!app->view.tool && game_key_repeated(&app->platform, key) &&
            !game_key_pressed(&app->platform, key)) {
            app->arrow_repeat[i] = true;
            int speed = (int)app->recenter_speed_idx + (i ? -1 : 1);
            if (speed >= 0 && speed < (int)RECENTER_SPEED_COUNT)
                app->recenter_speed_idx = (size_t)speed;
            app->view.recenter_speed = RECENTER_SPEEDS[app->recenter_speed_idx];
        }
        if (!game_key_down(&app->platform, key)) {
            app->arrow_down[i] = false;
            if (!app->arrow_repeat[i]) {
                app->view.tool = (app->view.tool + (i ? 1 : 2)) % 3;
                app->view.locked = app->view.relative = false;
            }
        }
    }
    if (ok_pressed && !ok_down) {
        /* Complete tap within one frame: toggle recenter immediately */
        short_ok(app);
        app->last_recenter_ms = now;
        app->ok_was_down = false;
        app->ok_long_fired = false;
    } else if (ok_down) {
        if (!app->ok_was_down) {
            app->ok_was_down = true;
            app->ok_down_ms = now;
            app->ok_long_fired = false;
        } else if (!app->ok_long_fired && (now - app->ok_down_ms >= KEY3_LONG_MS)) {
            app->ok_long_fired = true;
            if (!app->view.tool)
                app->view.observer_mode = !app->view.observer_mode;
            else if (app->view.online && app->attitude.ready) {
                app->view.locked = false;
                app->view.relative = !app->view.relative;
                if (app->view.relative)
                    app->reference = quat_conjugate(app->attitude.rotation);
            }
        }
    } else if (app->ok_was_down) {
        app->ok_was_down = false;
        if (!app->ok_long_fired) {
            short_ok(app);
            app->last_recenter_ms = now;
        }
        app->ok_long_fired = false;
    }
    return true;
}

static bool tick(void *userdata)
{
    app_t *app = userdata;
    if (!running)
        return false;
    uint64_t now = game_monotonic_ms();
    if (!process_imu_keys(app, now))
        return false;
    if (now < app->next_frame) {
        uint32_t wait = (uint32_t)(app->next_frame - now);
        if (wait > 16)
            wait = 16;
        game_platform_idle(&app->platform, wait);
        return true;
    }
    app->next_frame = now + FRAME_INTERVAL_MS;

    sample_imu(app, now);
    if (app->view.tool && !app->view.locked && app->attitude.ready) {
        attitude_t pose = app->attitude;
        pose.zero = app->reference;
        app->view.tilt = attitude_tilt(app->view.relative ? attitude_relative(&pose) : pose.rotation);
    }
    if (app->view.auto_recenter && app->view.online && app->attitude.ready) {
        float rec_dt = app->last_recenter_ms ? (float)(now - app->last_recenter_ms) / 1000.0f : 0.0f;
        if (rec_dt > 0.1f)
            rec_dt = 0.1f;
        attitude_recenter_step(&app->attitude, app->view.recenter_speed, rec_dt);
    }
    app->last_recenter_ms = now;

    if (app->view.show_data) {
        if (now < app->debug_next_draw)
            return true;
        app->debug_next_draw = now + DEBUG_REFRESH_MS;
        if (app->view.online && app->view.debug_samples)
            app->view.drift = quat_rotation_delta(app->debug_orientation, app->attitude.rotation);
    }

    game_framebuffer_t frame;
    if (!game_platform_acquire_frame(&app->platform, &frame))
        return false;
    imu_draw_scene(&frame, &app->attitude, &app->view);
    return game_platform_present(&app->platform);
}

int main(void)
{
    static app_t app;
    app.recenter_speed_idx = RECENTER_DEFAULT_IDX;
    app.view.recenter_speed = RECENTER_SPEEDS[app.recenter_speed_idx];
    app.view.observer_mode = true;
    app.view.auto_recenter = true;
    const char *prefs = "/sd/.passport-imu";
    char before[48], after[48];
    FILE *file = fopen(prefs, "r");
    unsigned tool, speed, observer, rec;
    if (file) {
        if (fscanf(file, "V1 %u %u %u %u", &tool, &speed, &observer, &rec) == 4 &&
            tool < 3 && speed < RECENTER_SPEED_COUNT && observer <= 1 && rec <= 1) {
            app.view.tool = tool;
            app.recenter_speed_idx = speed;
            app.view.recenter_speed = RECENTER_SPEEDS[speed];
            app.view.observer_mode = observer;
            app.view.auto_recenter = rec;
        }
        fclose(file);
    }
    snprintf(before, sizeof before, "V1 %u %zu %d %d", app.view.tool,
             app.recenter_speed_idx, app.view.observer_mode, app.view.auto_recenter);
    signal(SIGINT, stop_running);
    signal(SIGTERM, stop_running);
    if (!game_platform_init(&app.platform)) {
        fprintf(stderr, "imu_cube: failed to initialize platform\n");
        return 1;
    }
    attitude_reset(&app.attitude);
    game_run(&app.platform, tick, &app);
    if (app.view.online)
        imu_sensor_close(&app.sensor);
    int n = snprintf(after, sizeof after, "V1 %u %zu %d %d", app.view.tool,
                     app.recenter_speed_idx, app.view.observer_mode, app.view.auto_recenter);
    if (n > 0 && (size_t)n < sizeof after && strcmp(after, before))
        epass_replace_file(prefs, after, (size_t)n);
    game_platform_destroy(&app.platform);
    return 0;
}
