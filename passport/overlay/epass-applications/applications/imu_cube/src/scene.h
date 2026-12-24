#ifndef IMU_CUBE_SCENE_H
#define IMU_CUBE_SCENE_H

#include "attitude.h"
#include "epass_game.h"

typedef struct {
    unsigned tool; /* 0 cube, 1 bubble level, 2 inclinometer */
    bool locked, relative;
    vec3_t tilt;
    bool online;
    bool demo;
    bool show_data;
    bool calibration_skipped;
    bool legacy;
    bool auto_recenter;
    bool observer_mode;
    float recenter_speed;
    vec3_t accel;
    vec3_t gyro;
    vec3_t gyro_sum;
    vec3_t drift;
    unsigned debug_samples;
    float debug_seconds;
} imu_view_t;

void imu_draw_scene(game_framebuffer_t *fb, const attitude_t *attitude,
                    const imu_view_t *view);

#endif
