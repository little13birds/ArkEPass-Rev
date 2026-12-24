#ifndef IMU_CUBE_SENSOR_H
#define IMU_CUBE_SENSOR_H

#include "attitude.h"

typedef struct {
    int raw[3];
    int frequency;
    int original_frequency;
    float scale;
} imu_channel_t;

typedef struct {
    imu_channel_t channel[2];
    int motion_fd;
    unsigned demo_samples;
    bool demo;
} imu_sensor_t;

bool imu_sensor_open(imu_sensor_t *sensor);
bool imu_sensor_read(imu_sensor_t *sensor, vec3_t *accel, vec3_t *gyro);
void imu_sensor_close(imu_sensor_t *sensor);

#endif
