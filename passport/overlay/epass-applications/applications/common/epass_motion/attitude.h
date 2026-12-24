#ifndef IMU_CUBE_ATTITUDE_H
#define IMU_CUBE_ATTITUDE_H

#include <stdbool.h>

typedef struct { float x, y, z; } vec3_t;
typedef struct { float w, x, y, z; } quat_t;

enum { IMU_CALIBRATION_SAMPLES = 32 };

typedef enum {
    IMU_CAL_COLLECTING,
    IMU_CAL_ACCEL_OUT_OF_RANGE,
    IMU_CAL_TOO_MUCH_ROTATION,
} imu_calibration_state_t;

typedef struct {
    quat_t rotation;
    quat_t zero;
    vec3_t bias;
    vec3_t bias_sum;
    vec3_t gravity_sum;
    unsigned still_samples;
    imu_calibration_state_t calibration;
    bool ready;
} attitude_t;

/* Acceleration in m/s², angular velocity in rad/s. */
/* Screen axes, +Z out of the display. Tilt components in degrees. */
static inline vec3_t sensor_to_board(vec3_t v) { return (vec3_t){-v.y, v.x, v.z}; }
vec3_t attitude_tilt(quat_t pose);
void attitude_reset(attitude_t *attitude);
/* Start tracking with zero gyro bias and, when valid, one gravity sample. */
void attitude_start_uncalibrated(attitude_t *attitude, vec3_t accel);
void attitude_update(attitude_t *attitude, vec3_t accel, vec3_t gyro, float dt);
void attitude_recenter(attitude_t *attitude);
void attitude_recenter_step(attitude_t *attitude, float rate, float dt);
quat_t attitude_relative(const attitude_t *attitude);
quat_t quat_conjugate(quat_t quaternion);
/* Shortest rotation from the reference pose, expressed in its axes (radians). */
vec3_t quat_rotation_delta(quat_t reference, quat_t current);
vec3_t quat_rotate(quat_t quaternion, vec3_t vector);

#endif
