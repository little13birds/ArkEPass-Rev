#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

/*
 * Unified, UI-agnostic inverse solver mapping normalized screen-center offset
 * (vx, vy) in [-1, 1]^2 to a Passport board orientation quaternion matching the
 * canonical ARM firmware cursor pipeline (upstream epass_motion):
 *
 *   Forward (attitude_relative_cursor_deg + epass_imu_cursor_update):
 *     delta = q_twist(Z) * q_swing(rx, ry, 0)
 *     tilt_x_deg = ry_rad * (180 / pi)   (+ry = right edge down -> +x right)
 *     tilt_y_deg = rx_rad * (180 / pi)   (+rx = bottom edge down -> +y down)
 *     nx = clamp(apply_deadzone(tilt_x_deg, dz_deg) / (range_deg - dz_deg), -1, 1)
 *     ny = clamp(apply_deadzone(tilt_y_deg, dz_deg) / (range_deg - dz_deg), -1, 1)
 *
 * Host owns all tuning parameters here; ARM applies its own cursor speed/invert
 * settings independently without requiring 1:1 pointer coordinate sync.
 */
struct MouseImuParams {
    float sensitivity = 1.2f;       /* raw relative pixels -> normalized offset */
    float max_tilt_deg = 18.0f;     /* matches epass_imu_cursor default range_deg */
    float deadzone_norm = 0.03f;    /* Host virtual-stick radial/axis deadzone */
    float fw_deadzone_deg = 2.0f;   /* matches epass_imu_cursor default deadzone_deg */
    bool invert_x = false;
    bool invert_y = false;
    bool spring_center = false;     /* smoothly decay offset toward (0,0) when idle */
    float spring_rate = 6.0f;       /* 1/s exponential decay rate */
};

struct MouseImuSolution {
    glm::vec2 effective_norm{0.0f}; /* deadzone- & polarity-shaped [-1, 1]^2 */
    glm::vec2 tilt_deg{0.0f};       /* target (tilt_x_deg, tilt_y_deg) */
    glm::quat swing{1.0f, 0.0f, 0.0f, 0.0f};
};

class MouseImuSolver {
public:
    static constexpr float kPi = 3.14159265358979323846f;
    static constexpr float kDegToRad = kPi / 180.0f;

    MouseImuParams params;
    glm::vec2 offset{0.0f}; /* virtual stick in [-1, 1]^2 relative to screen center */
    glm::quat base_pose{1.0f, 0.0f, 0.0f, 0.0f};

    void reset()
    {
        offset = glm::vec2{0.0f};
    }

    void set_base(const glm::quat &q)
    {
        base_pose = glm::normalize(q);
    }

    void apply_relative_pixels(float dx_px, float dy_px, float ref_half_w, float ref_half_h)
    {
        const float hw = std::max(32.0f, ref_half_w);
        const float hh = std::max(32.0f, ref_half_h);
        offset.x = std::clamp(offset.x + (dx_px / hw) * params.sensitivity, -1.0f, 1.0f);
        offset.y = std::clamp(offset.y + (dy_px / hh) * params.sensitivity, -1.0f, 1.0f);
    }

    void step(float dt_s, bool moving)
    {
        if (params.spring_center && !moving && dt_s > 0.0f) {
            const float decay = std::exp(-std::max(0.1f, params.spring_rate) * std::min(dt_s, 0.1f));
            offset *= decay;
            if (glm::length(offset) < 0.002f)
                offset = glm::vec2{0.0f};
        }
    }

    static float shape_axis(float v, float dz)
    {
        const float av = std::fabs(v);
        if (av <= dz) return 0.0f;
        const float denom = std::max(0.05f, 1.0f - dz);
        const float s = std::clamp((av - dz) / denom, 0.0f, 1.0f);
        return (v >= 0.0f) ? s : -s;
    }

    static MouseImuSolution solve(glm::vec2 norm_offset, const MouseImuParams &p)
    {
        MouseImuSolution out{};
        const float vx = std::clamp(norm_offset.x, -1.0f, 1.0f);
        const float vy = std::clamp(norm_offset.y, -1.0f, 1.0f);
        /* Simulator default matches hardware "哪边低往哪边" (opposite of raw
         * Swing-Twist sign) while leaving Inv X / Inv Y unchecked. */
        float ex = -shape_axis(vx, std::clamp(p.deadzone_norm, 0.0f, 0.5f));
        float ey = -shape_axis(vy, std::clamp(p.deadzone_norm, 0.0f, 0.5f));
        if (p.invert_x) ex = -ex;
        if (p.invert_y) ey = -ey;
        out.effective_norm = glm::vec2{ex, ey};

        const float max_deg = std::clamp(p.max_tilt_deg, 1.0f, 60.0f);
        const float fw_dz = std::clamp(p.fw_deadzone_deg, 0.0f, max_deg * 0.5f);
        const float span = max_deg - fw_dz;

        auto to_tilt_deg = [fw_dz, span](float e) -> float {
            if (std::fabs(e) <= 1e-6f) return 0.0f;
            return (e > 0.0f ? fw_dz : -fw_dz) + e * span;
        };

        out.tilt_deg.x = to_tilt_deg(ex);
        out.tilt_deg.y = to_tilt_deg(ey);

        /* Inverse of attitude_relative_cursor_deg: (tilt_x, tilt_y) = (ry, rx) deg */
        const float rx = out.tilt_deg.y * kDegToRad;
        const float ry = out.tilt_deg.x * kDegToRad;
        const float theta = std::hypot(rx, ry);
        if (theta > 1e-6f) {
            const float half = 0.5f * theta;
            const float s = std::sin(half) / theta;
            out.swing = glm::normalize(glm::quat{std::cos(half), rx * s, ry * s, 0.0f});
        } else {
            out.swing = glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
        }
        return out;
    }

    MouseImuSolution current_solution() const
    {
        return solve(offset, params);
    }

    glm::quat current_pose() const
    {
        return glm::normalize(base_pose * current_solution().swing);
    }

    /* Exact forward check matching upstream attitude_relative_cursor_deg (for tests/HUD). */
    static glm::vec2 forward_cursor_deg(const glm::quat &base, const glm::quat &pose)
    {
        glm::quat delta = glm::conjugate(base) * pose;
        if (delta.w < 0.0f) delta = -delta;
        const float tn = std::hypot(delta.w, delta.z);
        glm::quat q_twist = (tn > 1e-6f)
                            ? glm::quat{delta.w / tn, 0.0f, 0.0f, delta.z / tn}
                            : glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
        glm::quat q_swing = glm::conjugate(q_twist) * delta;
        glm::vec3 axis{q_swing.x, q_swing.y, q_swing.z};
        const float norm = glm::length(axis);
        float k = (norm > 1e-6f) ? (2.0f * std::atan2(norm, std::fabs(q_swing.w)) / norm) : 2.0f;
        if (q_swing.w < 0.0f) k = -k;
        constexpr float kRadToDeg = 180.0f / kPi;
        return glm::vec2{axis.y * k * kRadToDeg, axis.x * k * kRadToDeg};
    }
};
