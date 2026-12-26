#pragma once

#include "sim_protocol.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

/* Simulates the physical Passport board orientation and produces both
 * board-frame physical quantities and LSM6DS3TR-C raw sensor-frame s16 counts
 * compatible with applications/common/epass_motion/attitude.c.
 *
 * sample_delta_packet() tracks the exact quantized orientation already sent to
 * the guest kernel so accumulated rotation angle is 100% conserved even across
 * rapid mouse bursts, ±2000 dps clamping, or irregular guest polling intervals. */
class ImuModel {
public:
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};      /* board -> world */
    glm::quat prev_rotation{1.0f, 0.0f, 0.0f, 0.0f}; /* visual step gyro */
    glm::quat tx_rotation{1.0f, 0.0f, 0.0f, 0.0f};   /* quantized pose sent to guest */
    glm::vec3 gyro_board{0.0f};   /* rad/s in board frame */
    glm::vec3 accel_board{0.0f, 0.0f, 9.80665f}; /* m/s^2 in board frame */
    glm::vec3 gyro_bias{0.0f};    /* optional rad/s bias in sensor frame */
    bool spring_back = false;
    bool inject_noise = false;

    void recenter();
    void set_preset(int preset_id);
    void apply_arcball_drag(float dx_px, float dy_px, float viewport_min_dim, bool world_space);
    void step(float dt_s, bool dragging);
    sim_imu_pkt_t sample_raw_packet() const;
    sim_imu_pkt_t sample_delta_packet(uint32_t dt_us);
    glm::vec3 euler_deg() const;
};
