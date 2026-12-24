#include "attitude.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "line %d: %s\n", __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

static const vec3_t upright = {0, 0, 9.80665f};

static void settle(attitude_t *a, vec3_t gravity, vec3_t bias)
{
    for (unsigned i = 0; i < 40; ++i)
        attitude_update(a, gravity, bias, 0.01f);
    CHECK(a->ready);
}

int main(void)
{
    attitude_t a;
    attitude_reset(&a);
    for (unsigned i = 0; i < 60; ++i)
        attitude_update(&a, upright, (vec3_t){0, 0, 0.5f}, 0.01f);
    CHECK(!a.ready);
    CHECK(a.calibration == IMU_CAL_TOO_MUCH_ROTATION && a.still_samples == 0);
    attitude_update(&a, (vec3_t){0}, (vec3_t){0}, 0.01f);
    CHECK(a.calibration == IMU_CAL_ACCEL_OUT_OF_RANGE && a.still_samples == 0);
    attitude_update(&a, upright, (vec3_t){0}, 0.01f);
    CHECK(a.calibration == IMU_CAL_COLLECTING && a.still_samples == 1);
    attitude_reset(&a);

    vec3_t bias = {0, 0, 0.04f};
    settle(&a, upright, bias);
    for (unsigned i = 0; i < 200; ++i)
        attitude_update(&a, upright, bias, 0.01f);
    vec3_t x = {1, 0, 0};
    vec3_t rotated = quat_rotate(attitude_relative(&a), x);
    CHECK(fabsf(rotated.y) < 0.001f);
    for (unsigned i = 0; i < 100; ++i)
        attitude_update(&a, upright, (vec3_t){0, 0, 1.6107963f}, 0.01f);
    rotated = quat_rotate(attitude_relative(&a), x);
    CHECK(fabsf(rotated.x) < 0.002f && rotated.y > 0.999f);
    attitude_recenter(&a);
    rotated = quat_rotate(attitude_relative(&a), x);
    CHECK(rotated.x > 0.999f && fabsf(rotated.y) < 0.002f);
    attitude_update(&a, upright, (vec3_t){0, 0, 1.0f}, 3.0f);
    CHECK(quat_rotate(attitude_relative(&a), x).x > 0.999f);

    attitude_reset(&a);
    settle(&a, upright, (vec3_t){0});
    vec3_t tilted = {-4.903325f, 0, 8.492808f};
    for (unsigned i = 0; i < 250; ++i)
        attitude_update(&a, tilted, (vec3_t){0}, 0.01f);
    vec3_t corrected = quat_rotate(a.rotation, tilted);
    CHECK(fabsf(corrected.x) < 0.03f && corrected.z > 9.8f);
    quat_t before = a.rotation;
    attitude_update(&a, (vec3_t){20, 20, 0}, (vec3_t){0}, 0.01f);
    CHECK(fabsf(before.y - a.rotation.y) < 0.00001f);

    attitude_reset(&a);
    settle(&a, upright, (vec3_t){0});
    for (unsigned i = 0; i < 100; ++i)
        attitude_update(&a, upright, (vec3_t){0, 0, 1.5707963f}, 0.01f);
    rotated = quat_rotate(attitude_relative(&a), x);
    CHECK(fabsf(rotated.x) < 0.05f && rotated.y > 0.99f);
    /* Gradual recenter relaxes back toward identity progressively, not in one step */
    attitude_recenter_step(&a, 1.0f, 0.25f);
    vec3_t mid = quat_rotate(attitude_relative(&a), x);
    CHECK(mid.x > 0.1f && mid.x < 0.8f && mid.y > 0.5f);
    for (unsigned i = 0; i < 400; ++i)
        attitude_recenter_step(&a, 2.0f, 0.03f);
    rotated = quat_rotate(attitude_relative(&a), x);
    CHECK(rotated.x > 0.999f && fabsf(rotated.y) < 0.002f);

    attitude_start_uncalibrated(&a, tilted);
    CHECK(a.ready && a.still_samples == 0 && a.bias.z == 0.0f);
    CHECK(quat_rotate(a.rotation, tilted).z > 9.8f);
    CHECK(quat_rotate(attitude_relative(&a), x).x > 0.999f);
    attitude_update(&a, tilted, (vec3_t){0, 0, 1.0f}, 0.03f);
    quat_t relative = attitude_relative(&a);
    CHECK(fabsf(relative.z) > 0.01f);
    attitude_recenter_step(&a, 4.0f, 1.0f);
    CHECK(fabsf(attitude_relative(&a).z) < fabsf(relative.z));

    attitude_start_uncalibrated(&a, (vec3_t){0});
    CHECK(a.ready && a.rotation.w == 1.0f);

    attitude_reset(&a);
    vec3_t upside_down = {0, 0, -9.80665f};
    settle(&a, upside_down, (vec3_t){0});
    CHECK(quat_rotate(a.rotation, upside_down).z > 9.8f);
    CHECK(quat_rotate(attitude_relative(&a), x).x > 0.999f);
    CHECK(fabsf(attitude_tilt(a.rotation).z - 180) < 0.01f);
    CHECK(attitude_tilt(attitude_relative(&a)).z < 0.01f);
    vec3_t tilt = attitude_tilt((quat_t){0.8660254f, 0.5f, 0, 0});
    CHECK(fabsf(tilt.y - 60) < 0.01f && fabsf(tilt.z - 60) < 0.01f);
    CHECK(sensor_to_board(x).y == 1);
    return 0;
}
