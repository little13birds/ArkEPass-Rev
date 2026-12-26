#include "imu_model.h"
#include "mouse_imu_solver.h"
#include "obj_loader.h"
#include "sim_protocol.h"

#include <cmath>
#include <cstdio>
#include <string>

#ifndef PASSPORT_SIM_ASSETS_DIR
#define PASSPORT_SIM_ASSETS_DIR "assets"
#endif

#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); \
            return 1;                                                          \
        }                                                                      \
    } while (0)

int main()
{
    /* Round-trip board <-> sensor coordinate conversion */
    sim_vec3_t b{ 1.25f, -3.5f, 9.81f };
    sim_vec3_t s = sim_board_to_sensor(b);
    sim_vec3_t b2 = sim_sensor_to_board(s);
    CHECK(std::fabs(b.x - b2.x) < 1e-5f && std::fabs(b.y - b2.y) < 1e-5f &&
          std::fabs(b.z - b2.z) < 1e-5f, "board<->sensor round-trip");

    /* Back view preset (7) must be upright (+Y -> +Y) and flipped 180 deg around Y (+Z -> -Z) */
    ImuModel imu;
    imu.set_preset(7);
    glm::vec3 up = imu.rotation * glm::vec3(0.0f, 1.0f, 0.0f);
    glm::vec3 fwd = imu.rotation * glm::vec3(0.0f, 0.0f, 1.0f);
    CHECK(glm::dot(up, glm::vec3(0.0f, 1.0f, 0.0f)) > 0.99f, "preset 7 upright");
    CHECK(glm::dot(fwd, glm::vec3(0.0f, 0.0f, -1.0f)) > 0.99f, "preset 7 faces rear");

    /* Flat preset gravity magnitude ~ 1g on sensor Z */
    imu.set_preset(0);
    imu.inject_noise = false;
    imu.step(0.016f, false);
    sim_imu_pkt_t raw = imu.sample_raw_packet();
    CHECK(raw.az > 15000 && raw.az < 17500, "flat gravity ~ +1g on az");

    /* CAD OBJ loads both solid and textured silkscreen geometry */
    ObjMesh mesh;
    std::string err;
    std::string obj_path = std::string(PASSPORT_SIM_ASSETS_DIR) + "/model/passport_device.obj";
    CHECK(load_obj_mesh(obj_path, mesh, &err), err.empty() ? "load_obj_mesh failed" : err.c_str());
    CHECK(mesh.loaded, "mesh.loaded");
    CHECK(!mesh.vertices.empty(), "solid vertices present");
    CHECK(!mesh.textured_vertices.empty(), "textured back silkscreen vertices present");
    CHECK(!mesh.texture_path.empty(), "texture path populated");

    /* Unified Mouse->IMU inverse solver exact round-trip vs firmware Swing-Twist forward */
    {
        MouseImuSolver solver;
        solver.params.max_tilt_deg = 18.0f;
        solver.params.deadzone_norm = 0.03f;
        solver.params.fw_deadzone_deg = 2.0f;
        solver.params.sensitivity = 1.0f;
        solver.set_base(glm::angleAxis(0.4f, glm::normalize(glm::vec3{0.2f, -0.5f, 0.8f})));

        const glm::vec2 cases[] = {
            { 0.0f, 0.0f },
            { 0.02f, -0.02f }, /* inside deadzone -> 0 */
            { 0.5f, 0.0f },
            { -1.0f, 0.75f },
            { 1.0f, -1.0f },
        };
        for (const auto &v : cases) {
            solver.offset = v;
            auto sol = solver.current_solution();
            glm::quat pose = solver.current_pose();
            glm::vec2 back = MouseImuSolver::forward_cursor_deg(solver.base_pose, pose);
            CHECK(std::fabs(back.x - sol.tilt_deg.x) < 0.05f &&
                  std::fabs(back.y - sol.tilt_deg.y) < 0.05f,
                  "MouseImuSolver inverse/forward Swing-Twist round-trip");
        }
        /* Deadzone check */
        solver.offset = glm::vec2{0.02f, -0.02f};
        CHECK(glm::length(solver.current_solution().tilt_deg) < 1e-4f, "deadzone zeros tilt");

        /* Clamping, default-inverted base (InvX=InvY=false), and InvX toggle check */
        solver.reset();
        CHECK(!solver.params.invert_x && !solver.params.invert_y, "InvX/InvY default unchecked");
        solver.apply_relative_pixels(5000.0f, -5000.0f, 180.0f, 320.0f);
        CHECK(solver.offset.x == 1.0f && solver.offset.y == -1.0f, "offset clamped to [-1,1]");
        auto def_sol = solver.current_solution();
        /* Default flips raw Swing-Twist so hardware "哪边低往哪边" moves cursor +X right / -Y up */
        CHECK(def_sol.tilt_deg.x < -17.5f && def_sol.tilt_deg.y > 17.5f, "default base sign inverted");
        solver.params.invert_x = true;
        auto inv_sol = solver.current_solution();
        CHECK(inv_sol.tilt_deg.x > 17.5f && inv_sol.tilt_deg.y > 17.5f, "invert_x flips tilt_x back");
    }

    /* Angle-conserving sample_delta_packet: rapid 15 deg jump across multiple ticks must sum to 15 deg */
    {
        ImuModel m;
        m.recenter();
        m.inject_noise = false;
        m.rotation = glm::angleAxis(15.0f * (3.14159265f / 180.0f), glm::vec3{0.0f, 1.0f, 0.0f});
        double acc_board_y_rad = 0.0;
        for (int i = 0; i < 6; ++i) {
            sim_imu_pkt_t p = m.sample_delta_packet(2000u); /* 2ms burst -> hits clamp on first ticks */
            sim_vec3_t gs{ p.gx * EPAS_GYRO_SCALE_RADS, p.gy * EPAS_GYRO_SCALE_RADS, p.gz * EPAS_GYRO_SCALE_RADS };
            sim_vec3_t gb = sim_sensor_to_board(gs);
            acc_board_y_rad += gb.y * (p.dt_us * 1e-6);
        }
        double acc_deg = acc_board_y_rad * (180.0 / 3.14159265);
        CHECK(std::fabs(acc_deg - 15.0) < 0.25, "angle-conserving gyro delta sums to ~15 deg");
    }

    std::printf("PASS: test_imu_and_obj (solid=%zu textured=%zu tex=%s)\n",
                mesh.vertices.size(), mesh.textured_vertices.size(), mesh.texture_path.c_str());
    return 0;
}
