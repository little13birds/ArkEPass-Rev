#include "imu_model.h"

#include <algorithm>
#include <cmath>
#include <random>

namespace {
constexpr float kGravity = 9.80665f;
constexpr float kRadToDeg = 57.295779513f;

int16_t clamp_s16(float v)
{
    if (v > 32767.0f) return 32767;
    if (v < -32768.0f) return -32768;
    return static_cast<int16_t>(std::lround(v));
}

float gauss_noise(float sigma)
{
    static thread_local std::mt19937 rng{0x5A17E123u};
    std::normal_distribution<float> dist(0.0f, sigma);
    return dist(rng);
}

glm::vec3 quat_log_rotvec(const glm::quat &q_from, const glm::quat &q_to)
{
    glm::quat dq = glm::conjugate(q_from) * q_to;
    if (dq.w < 0.0f) dq = -dq;
    glm::vec3 axis{dq.x, dq.y, dq.z};
    float norm = glm::length(axis);
    if (norm <= 1e-6f) return glm::vec3{0.0f};
    float angle = 2.0f * std::atan2(norm, dq.w);
    return (axis / norm) * angle;
}

glm::quat quat_exp_rotvec(const glm::vec3 &rv)
{
    float angle = glm::length(rv);
    if (angle <= 1e-6f) return glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
    return glm::angleAxis(angle, rv / angle);
}
} // namespace

void ImuModel::recenter()
{
    rotation = glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
    prev_rotation = rotation;
    tx_rotation = rotation;
    gyro_board = glm::vec3{0.0f};
    accel_board = glm::vec3{0.0f, 0.0f, kGravity};
}

void ImuModel::set_preset(int preset_id)
{
    const float rad = 1.0f / kRadToDeg;
    switch (preset_id) {
    case 0: rotation = glm::quat{1.0f, 0.0f, 0.0f, 0.0f}; break;
    case 1: rotation = glm::angleAxis(75.0f * rad, glm::vec3{1.0f, 0.0f, 0.0f}); break;
    case 2: rotation = glm::angleAxis(-15.0f * rad, glm::vec3{0.0f, 1.0f, 0.0f}); break;
    case 3: rotation = glm::angleAxis(15.0f * rad, glm::vec3{0.0f, 1.0f, 0.0f}); break;
    case 4: rotation = glm::angleAxis(-15.0f * rad, glm::vec3{1.0f, 0.0f, 0.0f}); break;
    case 5: rotation = glm::angleAxis(15.0f * rad, glm::vec3{1.0f, 0.0f, 0.0f}); break;
    case 6: rotation = glm::angleAxis(90.0f * rad, glm::vec3{0.0f, 0.0f, 1.0f}); break;
    case 7: rotation = glm::angleAxis(180.0f * rad, glm::vec3{0.0f, 1.0f, 0.0f}); break;
    default: break;
    }
    rotation = glm::normalize(rotation);
}

void ImuModel::apply_arcball_drag(float dx_px, float dy_px, float viewport_min_dim, bool world_space)
{
    if (viewport_min_dim < 1.0f) return;
    const float sens = 3.2f / viewport_min_dim;
    glm::quat qy = glm::angleAxis(dx_px * sens, glm::vec3{0.0f, 1.0f, 0.0f});
    glm::quat qx = glm::angleAxis(dy_px * sens, glm::vec3{1.0f, 0.0f, 0.0f});
    if (world_space)
        rotation = glm::normalize(qy * qx * rotation);
    else
        rotation = glm::normalize(rotation * qy * qx);
}

void ImuModel::step(float dt_s, bool dragging)
{
    if (dt_s < 0.001f) dt_s = 0.001f;
    if (dt_s > 0.1f) dt_s = 0.1f;

    if (spring_back && !dragging) {
        const float t = 1.0f - std::exp(-7.0f * dt_s);
        rotation = glm::normalize(glm::slerp(rotation, glm::quat{1.0f, 0.0f, 0.0f, 0.0f}, t));
    }

    gyro_board = quat_log_rotvec(prev_rotation, rotation) / dt_s;
    prev_rotation = rotation;
    accel_board = glm::conjugate(rotation) * glm::vec3{0.0f, 0.0f, kGravity};
}

sim_imu_pkt_t ImuModel::sample_raw_packet() const
{
    sim_vec3_t ab{accel_board.x, accel_board.y, accel_board.z};
    sim_vec3_t gb{gyro_board.x, gyro_board.y, gyro_board.z};
    sim_vec3_t as = sim_board_to_sensor(ab);
    sim_vec3_t gs = sim_board_to_sensor(gb);

    gs.x += gyro_bias.x;
    gs.y += gyro_bias.y;
    gs.z += gyro_bias.z;

    if (inject_noise) {
        as.x += gauss_noise(0.03f);
        as.y += gauss_noise(0.03f);
        as.z += gauss_noise(0.03f);
        gs.x += gauss_noise(0.004f);
        gs.y += gauss_noise(0.004f);
        gs.z += gauss_noise(0.004f);
    }

    sim_imu_pkt_t pkt{};
    pkt.ax = clamp_s16(as.x / EPAS_ACCEL_SCALE_MS2);
    pkt.ay = clamp_s16(as.y / EPAS_ACCEL_SCALE_MS2);
    pkt.az = clamp_s16(as.z / EPAS_ACCEL_SCALE_MS2);
    pkt.gx = clamp_s16(gs.x / EPAS_GYRO_SCALE_RADS);
    pkt.gy = clamp_s16(gs.y / EPAS_GYRO_SCALE_RADS);
    pkt.gz = clamp_s16(gs.z / EPAS_GYRO_SCALE_RADS);
    pkt.dt_us = 10000u;
    return pkt;
}

sim_imu_pkt_t ImuModel::sample_delta_packet(uint32_t dt_us)
{
    const uint32_t clamped_us = std::clamp<uint32_t>(dt_us, 1000u, 100000u);
    const float dt_s = static_cast<float>(clamped_us) * 1e-6f;

    glm::vec3 ab_v = glm::conjugate(rotation) * glm::vec3{0.0f, 0.0f, kGravity};
    glm::vec3 dtheta_b = quat_log_rotvec(tx_rotation, rotation);
    glm::vec3 g_b = dtheta_b / dt_s;

    sim_vec3_t as = sim_board_to_sensor({ab_v.x, ab_v.y, ab_v.z});
    sim_vec3_t gs = sim_board_to_sensor({g_b.x, g_b.y, g_b.z});
    gs.x += gyro_bias.x;
    gs.y += gyro_bias.y;
    gs.z += gyro_bias.z;

    if (inject_noise) {
        as.x += gauss_noise(0.03f);
        as.y += gauss_noise(0.03f);
        as.z += gauss_noise(0.03f);
        gs.x += gauss_noise(0.004f);
        gs.y += gauss_noise(0.004f);
        gs.z += gauss_noise(0.004f);
    }

    sim_imu_pkt_t pkt{};
    pkt.ax = clamp_s16(as.x / EPAS_ACCEL_SCALE_MS2);
    pkt.ay = clamp_s16(as.y / EPAS_ACCEL_SCALE_MS2);
    pkt.az = clamp_s16(as.z / EPAS_ACCEL_SCALE_MS2);
    pkt.gx = clamp_s16(gs.x / EPAS_GYRO_SCALE_RADS);
    pkt.gy = clamp_s16(gs.y / EPAS_GYRO_SCALE_RADS);
    pkt.gz = clamp_s16(gs.z / EPAS_GYRO_SCALE_RADS);
    pkt.dt_us = clamped_us;

    /* Advance tx_rotation strictly by the exact quantized angle transmitted,
     * so any ±2000 dps saturation or s16 rounding carries cleanly into next tick. */
    sim_vec3_t q_gs{
        static_cast<float>(pkt.gx) * EPAS_GYRO_SCALE_RADS - gyro_bias.x,
        static_cast<float>(pkt.gy) * EPAS_GYRO_SCALE_RADS - gyro_bias.y,
        static_cast<float>(pkt.gz) * EPAS_GYRO_SCALE_RADS - gyro_bias.z
    };
    if (!inject_noise) {
        sim_vec3_t q_gb = sim_sensor_to_board(q_gs);
        tx_rotation = glm::normalize(tx_rotation * quat_exp_rotvec(glm::vec3{q_gb.x, q_gb.y, q_gb.z} * dt_s));
    } else {
        tx_rotation = rotation;
    }

    return pkt;
}

glm::vec3 ImuModel::euler_deg() const
{
    return glm::eulerAngles(rotation) * kRadToDeg;
}
