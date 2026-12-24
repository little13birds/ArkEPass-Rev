#define _POSIX_C_SOURCE 200809L
#include "sensor.h"

#ifdef __EMSCRIPTEN__

bool imu_sensor_open(imu_sensor_t *sensor)
{
    *sensor = (imu_sensor_t){.demo = true, .motion_fd = -1};
    return true;
}

bool imu_sensor_read(imu_sensor_t *sensor, vec3_t *accel, vec3_t *gyro)
{
    *accel = (vec3_t){0, 0, 9.80665f};
    *gyro = (vec3_t){0, 0, sensor->demo_samples++ < 48 ? 0.0f : 0.55f};
    return true;
}

void imu_sensor_close(imu_sensor_t *sensor)
{
    (void)sensor;
}

#else

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef IIO_ROOT
#define IIO_ROOT "/sys/bus/iio/devices"
#endif

#define IMU_ODR 416

static const char *const names[] = {"lsm6ds3tr-c_accel", "lsm6ds3tr-c_gyro"};
static const char *const prefixes[] = {"in_accel", "in_anglvel"};

static bool write_rate(int fd, int rate)
{
    char text[24];
    int size = snprintf(text, sizeof(text), "%d\n", rate);
    return lseek(fd, 0, SEEK_SET) == 0 && write(fd, text, (size_t)size) == size;
}

static bool read_text(int fd, char *text, size_t capacity)
{
    if (fd < 0 || lseek(fd, 0, SEEK_SET) != 0)
        return false;
    ssize_t size = read(fd, text, capacity - 1);
    if (size <= 0)
        return false;
    if (text[size - 1] == '\n')
        --size;
    text[size] = '\0';
    return true;
}

static bool read_integer(int fd, int *value)
{
    char text[32];
    if (!read_text(fd, text, sizeof(text)))
        return false;
    char *end;
    errno = 0;
    long n = strtol(text, &end, 10);
    if (end == text || *end || errno || n < -32768 || n > 32767)
        return false;
    *value = (int)n;
    return true;
}

static bool open_channel(int device, unsigned index, imu_channel_t *channel)
{
    char filename[40];
    char text[48];
    snprintf(filename, sizeof(filename), "%s_scale", prefixes[index]);
    int fd = openat(device, filename, O_RDONLY | O_CLOEXEC);
    bool ok = read_text(fd, text, sizeof(text));
    if (fd >= 0)
        close(fd);
    if (!ok)
        return false;
    char *end;
    channel->scale = strtof(text, &end);
    if (end == text || *end || !isfinite(channel->scale) || channel->scale <= 0)
        return false;

    for (unsigned axis = 0; axis < 3; ++axis) {
        snprintf(filename, sizeof(filename), "%s_%c_raw", prefixes[index], "xyz"[axis]);
        channel->raw[axis] = openat(device, filename, O_RDONLY | O_CLOEXEC);
        if (channel->raw[axis] < 0)
            return false;
    }

    channel->frequency = openat(device, "sampling_frequency", O_RDWR | O_CLOEXEC);
    return true;
}

static bool prepare_legacy_channel(imu_channel_t *channel)
{
    int original;
    if (!read_integer(channel->frequency, &original) || original <= 0)
        return false;
    if (!write_rate(channel->frequency, IMU_ODR))
        return false;
    channel->original_frequency = original;
    return true;
}

bool imu_sensor_open(imu_sensor_t *sensor)
{
    const imu_channel_t closed = {.raw = {-1, -1, -1}, .frequency = -1};
    *sensor = (imu_sensor_t){.channel = {closed, closed}, .motion_fd = -1};
    DIR *directory = opendir(IIO_ROOT);
    if (!directory)
        return false;

    unsigned found = 0;
    struct dirent *entry;
    while (found != 3 && (entry = readdir(directory))) {
        if (strncmp(entry->d_name, "iio:device", 10))
            continue;
        int device = openat(dirfd(directory), entry->d_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (device < 0)
            continue;
        int fd = openat(device, "name", O_RDONLY | O_CLOEXEC);
        char name[48];
        bool named = read_text(fd, name, sizeof(name));
        if (fd >= 0)
            close(fd);
        if (named) {
            for (unsigned index = 0; index < 2; ++index) {
                if (!(found & (1u << index)) && !strcmp(name, names[index])) {
                    if (!open_channel(device, index, &sensor->channel[index])) {
                        perror("imu_cube: opening LSM6DS3TR-C IIO channels");
                        close(device);
                        closedir(directory);
                        imu_sensor_close(sensor);
                        return false;
                    }
                    if (index == 0)
                        sensor->motion_fd = openat(device, "passport_motion_raw",
                                                   O_RDONLY | O_CLOEXEC);
                    found |= 1u << index;
                }
            }
        }
        close(device);
    }
    closedir(directory);
    if (found == 3 && (sensor->motion_fd >= 0 ||
                       (prepare_legacy_channel(&sensor->channel[0]) &&
                        prepare_legacy_channel(&sensor->channel[1]))))
        return true;
    imu_sensor_close(sensor);
    return false;
}

static bool read_channel(const imu_channel_t *channel, vec3_t *value)
{
    int x, y, z;
    if (!read_integer(channel->raw[0], &x) ||
        !read_integer(channel->raw[1], &y) ||
        !read_integer(channel->raw[2], &z))
        return false;
    float scale = channel->scale;
    *value = (vec3_t){x * scale, y * scale, z * scale};
    return true;
}

bool imu_sensor_read(imu_sensor_t *sensor, vec3_t *accel, vec3_t *gyro)
{
    if (sensor->motion_fd >= 0) {
        char text[80], trailing;
        int a[3], g[3];
        if (!read_text(sensor->motion_fd, text, sizeof(text)) ||
            sscanf(text, "%d %d %d %d %d %d %c",
                   &a[0], &a[1], &a[2], &g[0], &g[1], &g[2], &trailing) != 6)
            return false;
        float as = sensor->channel[0].scale;
        float gs = sensor->channel[1].scale;
        *accel = (vec3_t){a[0]*as, a[1]*as, a[2]*as};
        *gyro = (vec3_t){g[0]*gs, g[1]*gs, g[2]*gs};
        return true;
    }
    return read_channel(&sensor->channel[0], accel) &&
           read_channel(&sensor->channel[1], gyro);
}

void imu_sensor_close(imu_sensor_t *sensor)
{
    if (sensor->motion_fd >= 0) {
        close(sensor->motion_fd);
        sensor->motion_fd = -1;
    }
    for (unsigned i = 0; i < 2; ++i) {
        imu_channel_t *channel = &sensor->channel[i];
        if (channel->frequency >= 0) {
            if (channel->original_frequency > 0 &&
                !write_rate(channel->frequency, channel->original_frequency))
                perror("imu_cube: restoring IIO sampling frequency");
            close(channel->frequency);
            channel->frequency = -1;
        }
        for (unsigned axis = 0; axis < 3; ++axis) {
            if (channel->raw[axis] >= 0) {
                close(channel->raw[axis]);
                channel->raw[axis] = -1;
            }
        }
    }
}

#endif
