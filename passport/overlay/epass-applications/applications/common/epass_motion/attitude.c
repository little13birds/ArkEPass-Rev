#include "attitude.h"

#include <math.h>

#define GRAVITY 9.80665f

static const quat_t identity = {1, 0, 0, 0};

static vec3_t add(vec3_t a, vec3_t b)
{
    return (vec3_t){a.x + b.x, a.y + b.y, a.z + b.z};
}

static vec3_t scale(vec3_t v, float k)
{
    return (vec3_t){v.x * k, v.y * k, v.z * k};
}

static vec3_t cross(vec3_t a, vec3_t b)
{
    return (vec3_t){a.y * b.z - a.z * b.y,
                    a.z * b.x - a.x * b.z,
                    a.x * b.y - a.y * b.x};
}

static float length(vec3_t v)
{
    return sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
}

quat_t quat_conjugate(quat_t q)
{
    return (quat_t){q.w, -q.x, -q.y, -q.z};
}

static quat_t conjugate(quat_t q)
{
    return quat_conjugate(q);
}

static quat_t multiply(quat_t a, quat_t b)
{
    return (quat_t){
        a.w*b.w - a.x*b.x - a.y*b.y - a.z*b.z,
        a.w*b.x + a.x*b.w + a.y*b.z - a.z*b.y,
        a.w*b.y - a.x*b.z + a.y*b.w + a.z*b.x,
        a.w*b.z + a.x*b.y - a.y*b.x + a.z*b.w,
    };
}

static quat_t normalize(quat_t q)
{
    float inv = 1.0f / sqrtf(q.w*q.w + q.x*q.x + q.y*q.y + q.z*q.z);
    return (quat_t){q.w * inv, q.x * inv, q.y * inv, q.z * inv};
}

static quat_t slerp(quat_t a, quat_t b, float t)
{
    if (t <= 0.0f)
        return a;
    if (t >= 1.0f)
        return b;
    float dot = a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
    if (dot < 0.0f) {
        b = (quat_t){-b.w, -b.x, -b.y, -b.z};
        dot = -dot;
    }
    if (dot > 0.9995f) {
        return normalize((quat_t){
            a.w + t * (b.w - a.w),
            a.x + t * (b.x - a.x),
            a.y + t * (b.y - a.y),
            a.z + t * (b.z - a.z),
        });
    }
    float theta = acosf(dot);
    float sin_theta = sinf(theta);
    float w0 = sinf((1.0f - t) * theta) / sin_theta;
    float w1 = sinf(t * theta) / sin_theta;
    return normalize((quat_t){
        w0 * a.w + w1 * b.w,
        w0 * a.x + w1 * b.x,
        w0 * a.y + w1 * b.y,
        w0 * a.z + w1 * b.z,
    });
}

vec3_t quat_rotation_delta(quat_t reference, quat_t current)
{
    quat_t delta = multiply(quat_conjugate(reference), current);
    vec3_t axis = {delta.x, delta.y, delta.z};
    float norm = length(axis);
    float angle_per_unit = norm > 1e-6f ? 2.0f * atan2f(norm, fabsf(delta.w)) / norm : 2.0f;
    return scale(axis, delta.w < 0.0f ? -angle_per_unit : angle_per_unit);
}

vec3_t quat_rotate(quat_t q, vec3_t vector)
{
    vec3_t axis = {q.x, q.y, q.z};
    vec3_t t = scale(cross(axis, vector), 2.0f);
    return add(vector, add(scale(t, q.w), cross(axis, t)));
}

vec3_t attitude_tilt(quat_t pose)
{
    vec3_t up = quat_rotate(quat_conjugate(pose), (vec3_t){0, 0, 1});
    const float deg = 57.29577951f;
    return (vec3_t){atan2f(up.x, hypotf(up.y, up.z)) * deg,
                    atan2f(up.y, hypotf(up.x, up.z)) * deg,
                    atan2f(hypotf(up.x, up.y), up.z) * deg};
}

void attitude_reset(attitude_t *attitude)
{
    *attitude = (attitude_t){.rotation = identity, .zero = identity};
}

static void set_starting_pose(attitude_t *a, vec3_t up)
{
    /* Choose a half-turn about X when the measured gravity is antiparallel. */
    a->rotation = up.z < -0.9999f ? (quat_t){0, 1, 0, 0}
                                  : normalize((quat_t){1.0f + up.z, up.y, -up.x, 0});
    a->zero = conjugate(a->rotation);
}

void attitude_start_uncalibrated(attitude_t *a, vec3_t accel)
{
    attitude_reset(a);
    float acceleration = length(accel);
    if (fabsf(acceleration - GRAVITY) <= 0.7f)
        set_starting_pose(a, scale(accel, 1.0f / acceleration));
    a->ready = true;
}

static void calibrate(attitude_t *a, vec3_t accel, vec3_t gyro, float acceleration)
{
    a->calibration = IMU_CAL_COLLECTING;
    if (fabsf(acceleration - GRAVITY) > 0.7f)
        a->calibration = IMU_CAL_ACCEL_OUT_OF_RANGE;
    else if (length(gyro) > 0.12f)
        a->calibration = IMU_CAL_TOO_MUCH_ROTATION;
    if (a->calibration != IMU_CAL_COLLECTING) {
        a->still_samples = 0;
        a->bias_sum = (vec3_t){0};
        a->gravity_sum = (vec3_t){0};
        return;
    }
    a->bias_sum = add(a->bias_sum, gyro);
    a->gravity_sum = add(a->gravity_sum, accel);
    if (++a->still_samples < IMU_CALIBRATION_SAMPLES)
        return;

    a->bias = scale(a->bias_sum, 1.0f / IMU_CALIBRATION_SAMPLES);
    set_starting_pose(a, scale(a->gravity_sum, 1.0f / length(a->gravity_sum)));
    a->ready = true;
}

void attitude_update(attitude_t *a, vec3_t accel, vec3_t gyro, float dt)
{
    float acceleration = length(accel);
    if (!a->ready) {
        calibrate(a, accel, gyro, acceleration);
        return;
    }
    if (dt <= 0.0f || dt > 0.12f)
        return;

    vec3_t rate = add(gyro, scale(a->bias, -1.0f));
    /* Trust gravity less during translation. The cross product is in sensor axes. */
    float trust = fmaxf(0.0f, 1.0f - fabsf(acceleration - GRAVITY) / 2.0f);
    if (trust > 0.0f) {
        vec3_t measured_up = scale(accel, 1.0f / acceleration);
        vec3_t expected_up = quat_rotate(conjugate(a->rotation), (vec3_t){0, 0, 1});
        rate = add(rate, scale(cross(measured_up, expected_up), 2.2f * trust));
    }
    quat_t q = a->rotation;
    quat_t dq = multiply(q, (quat_t){0, rate.x, rate.y, rate.z});
    float step = 0.5f * dt;
    a->rotation = normalize((quat_t){q.w + step*dq.w, q.x + step*dq.x,
                                     q.y + step*dq.y, q.z + step*dq.z});
}

void attitude_recenter(attitude_t *attitude)
{
    attitude->zero = conjugate(attitude->rotation);
}

void attitude_recenter_step(attitude_t *attitude, float rate, float dt)
{
    if (!attitude->ready || rate <= 0.0f || dt <= 0.0f)
        return;
    float t = 1.0f - expf(-rate * dt);
    attitude->zero = slerp(attitude->zero, conjugate(attitude->rotation), t);
}

quat_t attitude_relative(const attitude_t *attitude)
{
    return multiply(attitude->zero, attitude->rotation);
}
