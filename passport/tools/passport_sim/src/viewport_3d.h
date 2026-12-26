#pragma once

#include "gl_mini.h"
#include "obj_loader.h"

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <string>

class Viewport3D {
public:
    Viewport3D() = default;
    ~Viewport3D();

    bool init(const std::string &assets_dir);
    void shutdown();

    void resize(int w, int h);
    void render(const glm::quat &board_rot, bool key_down[5], bool fel_active,
                bool show_board_axes, bool show_sensor_axes,
                bool use_cad_mesh);

    bool try_reload_cad_mesh(const std::string &obj_path);
    bool has_cad_mesh() const { return cad_loaded_; }
    bool has_cad_texture() const { return cad_tex_ != 0; }
    size_t cad_triangle_count() const { return cad_tri_count_; }

    GLuint color_texture() const { return fbo_tex_; }
    int width() const { return fbo_w_; }
    int height() const { return fbo_h_; }

    float cam_distance = 175.0f;
    glm::vec2 cam_pan{0.0f, 0.0f};
    void reset_camera();

private:
    void build_parametric_mesh();
    void ensure_fbo(int w, int h);
    GLuint load_texture_2d(const std::string &path);

    GLuint prog_lit_ = 0;
    GLuint prog_line_ = 0;
    GLint u_mvp_lit_ = -1;
    GLint u_model_lit_ = -1;
    GLint u_tint_lit_ = -1;
    GLint u_use_tex_ = -1;
    GLint u_tex_ = -1;
    GLint u_mvp_line_ = -1;

    GLuint vao_box_ = 0, vbo_box_ = 0;
    int box_vert_count_ = 0;
    GLuint vao_keys_ = 0, vbo_keys_ = 0;
    int key_vert_offsets_[6]{};
    int key_vert_count_ = 0;

    GLuint vao_cad_ = 0, vbo_cad_ = 0;
    GLuint vao_cad_tex_ = 0, vbo_cad_tex_ = 0;
    GLuint cad_tex_ = 0;
    size_t cad_solid_verts_ = 0;
    size_t cad_tex_verts_ = 0;
    bool cad_loaded_ = false;
    size_t cad_tri_count_ = 0;

    GLuint vao_axes_ = 0, vbo_axes_ = 0;
    int axes_vert_count_ = 0;

    GLuint fbo_ = 0, fbo_tex_ = 0, fbo_depth_ = 0;
    int fbo_w_ = 0, fbo_h_ = 0;
};
