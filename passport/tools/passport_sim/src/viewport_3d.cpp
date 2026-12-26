#include "viewport_3d.h"

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <vector>

namespace {
struct LitVert {
    glm::vec3 pos;
    glm::vec3 norm;
    glm::vec3 col;
    glm::vec2 uv;
};

struct LineVert {
    glm::vec3 pos;
    glm::vec3 col;
};

const char *kLitVS = R"(
#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNorm;
layout(location = 2) in vec3 aCol;
layout(location = 3) in vec2 aUV;
uniform mat4 uMVP;
uniform mat4 uModel;
out vec3 vNorm;
out vec3 vCol;
out vec2 vUV;
void main() {
    gl_Position = uMVP * vec4(aPos, 1.0);
    vNorm = mat3(uModel) * aNorm;
    vCol = aCol;
    vUV = aUV;
}
)";

const char *kLitFS = R"(
#version 330 core
in vec3 vNorm;
in vec3 vCol;
in vec2 vUV;
uniform vec3 uTint;
uniform int uUseTex;
uniform sampler2D uTex;
out vec4 FragColor;
void main() {
    vec3 n = normalize(vNorm);
    vec3 l1 = normalize(vec3(0.45, 0.72, 0.85));
    vec3 l2 = normalize(vec3(-0.65, -0.35, -0.55));
    float d1 = max(dot(n, l1), 0.0);
    float d2 = max(dot(n, l2), 0.0) * 0.35;
    vec3 v = normalize(vec3(0.0, 0.0, 1.0));
    vec3 h = normalize(l1 + v);
    float spec = pow(max(dot(n, h), 0.0), 32.0) * 0.22;
    vec3 base = (uUseTex != 0) ? texture(uTex, vUV).rgb : vCol;
    vec3 color = (base * uTint) * (0.28 + 0.72 * d1 + d2) + vec3(spec);
    FragColor = vec4(color, 1.0);
}
)";

const char *kLineVS = R"(
#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aCol;
uniform mat4 uMVP;
out vec3 vCol;
void main() {
    gl_Position = uMVP * vec4(aPos, 1.0);
    vCol = aCol;
}
)";

const char *kLineFS = R"(
#version 330 core
in vec3 vCol;
out vec4 FragColor;
void main() {
    FragColor = vec4(vCol, 1.0);
}
)";

GLuint compile_shader(GLenum type, const char *src)
{
    GLuint s = pglCreateShader(type);
    pglShaderSource(s, 1, &src, nullptr);
    pglCompileShader(s);
    GLint ok = 0;
    pglGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        pglDeleteShader(s);
        return 0;
    }
    return s;
}

GLuint link_program(const char *vs_src, const char *fs_src)
{
    GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
    if (!vs || !fs) return 0;
    GLuint p = pglCreateProgram();
    pglAttachShader(p, vs);
    pglAttachShader(p, fs);
    pglLinkProgram(p);
    pglDeleteShader(vs);
    pglDeleteShader(fs);
    GLint ok = 0;
    pglGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        pglDeleteProgram(p);
        return 0;
    }
    return p;
}

void push_quad(std::vector<LitVert> &out, glm::vec3 a, glm::vec3 b, glm::vec3 c, glm::vec3 d,
               glm::vec3 n, glm::vec3 col)
{
    out.push_back({a, n, col, {0.0f, 0.0f}});
    out.push_back({b, n, col, {1.0f, 0.0f}});
    out.push_back({c, n, col, {1.0f, 1.0f}});
    out.push_back({a, n, col, {0.0f, 0.0f}});
    out.push_back({c, n, col, {1.0f, 1.0f}});
    out.push_back({d, n, col, {0.0f, 1.0f}});
}

void push_box(std::vector<LitVert> &out, glm::vec3 center, glm::vec3 size, glm::vec3 col)
{
    glm::vec3 h = size * 0.5f;
    float x0 = center.x - h.x, x1 = center.x + h.x;
    float y0 = center.y - h.y, y1 = center.y + h.y;
    float z0 = center.z - h.z, z1 = center.z + h.z;
    push_quad(out, {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}, {0, 0, 1}, col);
    push_quad(out, {x1, y0, z0}, {x0, y0, z0}, {x0, y1, z0}, {x1, y1, z0}, {0, 0, -1}, col);
    push_quad(out, {x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, {x0, y1, z0}, {-1, 0, 0}, col);
    push_quad(out, {x1, y0, z1}, {x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, {1, 0, 0}, col);
    push_quad(out, {x0, y1, z1}, {x1, y1, z1}, {x1, y1, z0}, {x0, y1, z0}, {0, 1, 0}, col);
    push_quad(out, {x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}, {0, -1, 0}, col);
}

void push_line(std::vector<LineVert> &out, glm::vec3 a, glm::vec3 b, glm::vec3 col)
{
    out.push_back({a, col});
    out.push_back({b, col});
}

void setup_lit_vao(GLuint &vao, GLuint &vbo, const std::vector<LitVert> &verts)
{
    if (vao) pglDeleteVertexArrays(1, &vao);
    if (vbo) pglDeleteBuffers(1, &vbo);
    pglGenVertexArrays(1, &vao);
    pglGenBuffers(1, &vbo);
    pglBindVertexArray(vao);
    pglBindBuffer(GL_ARRAY_BUFFER, vbo);
    pglBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(verts.size() * sizeof(LitVert)),
                  verts.data(), GL_STATIC_DRAW);
    pglEnableVertexAttribArray(0);
    pglVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(LitVert), reinterpret_cast<void *>(0));
    pglEnableVertexAttribArray(1);
    pglVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(LitVert),
                           reinterpret_cast<void *>(offsetof(LitVert, norm)));
    pglEnableVertexAttribArray(2);
    pglVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, sizeof(LitVert),
                           reinterpret_cast<void *>(offsetof(LitVert, col)));
    pglEnableVertexAttribArray(3);
    pglVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, sizeof(LitVert),
                           reinterpret_cast<void *>(offsetof(LitVert, uv)));
    pglBindVertexArray(0);
}
} // namespace

Viewport3D::~Viewport3D()
{
    shutdown();
}

void Viewport3D::reset_camera()
{
    cam_distance = 175.0f;
    cam_pan = glm::vec2{0.0f, 0.0f};
}

bool Viewport3D::init(const std::string &assets_dir)
{
    prog_lit_ = link_program(kLitVS, kLitFS);
    prog_line_ = link_program(kLineVS, kLineFS);
    if (!prog_lit_ || !prog_line_) return false;

    u_mvp_lit_ = pglGetUniformLocation(prog_lit_, "uMVP");
    u_model_lit_ = pglGetUniformLocation(prog_lit_, "uModel");
    u_tint_lit_ = pglGetUniformLocation(prog_lit_, "uTint");
    u_use_tex_ = pglGetUniformLocation(prog_lit_, "uUseTex");
    u_tex_ = pglGetUniformLocation(prog_lit_, "uTex");
    u_mvp_line_ = pglGetUniformLocation(prog_line_, "uMVP");

    build_parametric_mesh();
    (void)try_reload_cad_mesh(assets_dir + "/model/passport_device.obj");
    return true;
}

void Viewport3D::shutdown()
{
    if (fbo_) { pglDeleteFramebuffers(1, &fbo_); fbo_ = 0; }
    if (fbo_tex_) { pglDeleteTextures(1, &fbo_tex_); fbo_tex_ = 0; }
    if (fbo_depth_) { pglDeleteRenderbuffers(1, &fbo_depth_); fbo_depth_ = 0; }
    if (cad_tex_) { pglDeleteTextures(1, &cad_tex_); cad_tex_ = 0; }
    if (vao_box_) { pglDeleteVertexArrays(1, &vao_box_); vao_box_ = 0; }
    if (vbo_box_) { pglDeleteBuffers(1, &vbo_box_); vbo_box_ = 0; }
    if (vao_keys_) { pglDeleteVertexArrays(1, &vao_keys_); vao_keys_ = 0; }
    if (vbo_keys_) { pglDeleteBuffers(1, &vbo_keys_); vbo_keys_ = 0; }
    if (vao_cad_) { pglDeleteVertexArrays(1, &vao_cad_); vao_cad_ = 0; }
    if (vbo_cad_) { pglDeleteBuffers(1, &vbo_cad_); vbo_cad_ = 0; }
    if (vao_cad_tex_) { pglDeleteVertexArrays(1, &vao_cad_tex_); vao_cad_tex_ = 0; }
    if (vbo_cad_tex_) { pglDeleteBuffers(1, &vbo_cad_tex_); vbo_cad_tex_ = 0; }
    if (vao_axes_) { pglDeleteVertexArrays(1, &vao_axes_); vao_axes_ = 0; }
    if (vbo_axes_) { pglDeleteBuffers(1, &vbo_axes_); vbo_axes_ = 0; }
    if (prog_lit_) { pglDeleteProgram(prog_lit_); prog_lit_ = 0; }
    if (prog_line_) { pglDeleteProgram(prog_line_); prog_line_ = 0; }
}

GLuint Viewport3D::load_texture_2d(const std::string &path)
{
    int w = 0, h = 0, ch = 0;
    stbi_set_flip_vertically_on_load(1);
    unsigned char *data = stbi_load(path.c_str(), &w, &h, &ch, 4);
    if (!data || w <= 0 || h <= 0) {
        if (data) stbi_image_free(data);
        return 0;
    }
    GLuint tex = 0;
    pglGenTextures(1, &tex);
    pglBindTexture(GL_TEXTURE_2D, tex);
    pglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    pglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    pglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    pglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    pglPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    pglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
    pglBindTexture(GL_TEXTURE_2D, 0);
    stbi_image_free(data);
    return tex;
}

void Viewport3D::build_parametric_mesh()
{
    std::vector<LitVert> body;
    const glm::vec3 silver{0.73f, 0.75f, 0.78f};
    const glm::vec3 silver_dk{0.52f, 0.54f, 0.58f};
    const glm::vec3 bezel{0.08f, 0.09f, 0.11f};
    const glm::vec3 lcd{0.04f, 0.07f, 0.11f};
    const glm::vec3 pcb_blk{0.10f, 0.11f, 0.12f};
    const glm::vec3 accent{0.62f, 0.44f, 0.78f};
    const glm::vec3 screw{0.46f, 0.49f, 0.53f};
    const glm::vec3 silk{0.82f, 0.85f, 0.88f};
    const glm::vec3 port{0.05f, 0.05f, 0.06f};
    const glm::vec3 top_strip{0.25f, 0.52f, 0.86f};

    push_box(body, {0.0f, 0.0f, 0.8f}, {50.5f, 100.0f, 9.0f}, silver);
    push_box(body, {0.0f, 0.0f, -4.5f}, {50.5f, 100.0f, 1.6f}, pcb_blk);
    push_box(body, {4.0f, 26.0f, -5.36f}, {32.0f, 22.0f, 0.15f}, silk);
    push_box(body, {0.0f, -38.0f, -5.36f}, {42.0f, 8.0f, 0.15f}, silk);
    push_box(body, {25.3f, 0.0f, 0.5f}, {0.35f, 1.5f, 8.8f}, accent);
    push_box(body, {0.0f, -2.5f, 5.38f}, {43.5f, 75.5f, 0.3f}, bezel);
    push_box(body, {0.0f, -2.5f, 5.56f}, {39.0f, 69.3f, 0.12f}, lcd);
    push_box(body, {0.0f, 31.6f, 5.64f}, {34.0f, 1.2f, 0.08f}, top_strip);
    push_box(body, {0.0f, 44.5f, 5.35f}, {22.0f, 3.2f, 0.4f}, port);
    const float sx = 21.8f, sy = 46.2f;
    for (float cx : {-sx, sx}) {
        for (float cy : {-sy, sy}) {
            push_box(body, {cx, cy, 5.45f}, {4.2f, 4.2f, 0.6f}, screw);
            push_box(body, {cx, cy, -5.65f}, {4.2f, 4.2f, 0.9f}, screw);
        }
    }
    push_box(body, {-15.0f, -50.1f, -0.5f}, {6.2f, 0.5f, 6.2f}, port);
    push_box(body, {0.0f, -50.1f, -0.5f}, {9.4f, 0.5f, 3.6f}, port);
    push_box(body, {15.0f, -50.1f, -0.5f}, {13.5f, 0.5f, 5.8f}, port);
    push_box(body, {-25.35f, -15.5f, 0.2f}, {0.5f, 14.5f, 2.8f}, port);
    push_box(body, {25.3f, 22.0f, 0.8f}, {0.3f, 48.0f, 7.6f}, silver_dk);

    box_vert_count_ = static_cast<int>(body.size());
    setup_lit_vao(vao_box_, vbo_box_, body);

    std::vector<LitVert> keys;
    const float key_y[6] = {37.0f, 27.0f, 17.0f, 7.0f, -35.0f, -3.0f};
    const glm::vec3 key_col[6] = {
        {0.42f, 0.48f, 0.56f}, {0.42f, 0.48f, 0.56f}, {0.42f, 0.48f, 0.56f},
        {0.42f, 0.48f, 0.56f}, {0.72f, 0.34f, 0.30f}, {0.50f, 0.50f, 0.52f},
    };
    for (int i = 0; i < 6; ++i) {
        key_vert_offsets_[i] = static_cast<int>(keys.size());
        push_box(keys, {-25.8f, key_y[i], 0.2f}, {1.8f, 5.2f, 3.6f}, key_col[i]);
    }
    key_vert_count_ = static_cast<int>(keys.size());
    setup_lit_vao(vao_keys_, vbo_keys_, keys);

    std::vector<LineVert> axes;
    const float L = 62.0f;
    push_line(axes, {0, 0, 0}, {L, 0, 0}, {0.95f, 0.30f, 0.30f});
    push_line(axes, {0, 0, 0}, {0, L, 0}, {0.30f, 0.90f, 0.45f});
    push_line(axes, {0, 0, 0}, {0, 0, L}, {0.35f, 0.65f, 1.00f});
    for (int d = 0; d < 6; ++d) {
        float t0 = static_cast<float>(d) * 9.0f;
        float t1 = t0 + 5.0f;
        push_line(axes, {0, t0, 2.0f}, {0, t1, 2.0f}, {1.0f, 0.72f, 0.25f});
        push_line(axes, {-t0, 0, 2.0f}, {-t1, 0, 2.0f}, {0.75f, 0.45f, 0.95f});
    }
    axes_vert_count_ = static_cast<int>(axes.size());
    pglGenVertexArrays(1, &vao_axes_);
    pglGenBuffers(1, &vbo_axes_);
    pglBindVertexArray(vao_axes_);
    pglBindBuffer(GL_ARRAY_BUFFER, vbo_axes_);
    pglBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(axes.size() * sizeof(LineVert)), axes.data(), GL_STATIC_DRAW);
    pglEnableVertexAttribArray(0);
    pglVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(LineVert), reinterpret_cast<void *>(0));
    pglEnableVertexAttribArray(1);
    pglVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(LineVert), reinterpret_cast<void *>(offsetof(LineVert, col)));
    pglBindVertexArray(0);
}

bool Viewport3D::try_reload_cad_mesh(const std::string &obj_path)
{
    ObjMesh mesh;
    if (!load_obj_mesh(obj_path, mesh)) return false;

    std::vector<LitVert> solid;
    solid.reserve(mesh.vertices.size());
    for (const auto &v : mesh.vertices)
        solid.push_back({v.pos, v.normal, v.color, v.uv});

    std::vector<LitVert> tex_verts;
    tex_verts.reserve(mesh.textured_vertices.size());
    for (const auto &v : mesh.textured_vertices)
        tex_verts.push_back({v.pos, v.normal, v.color, v.uv});

    if (cad_tex_) { pglDeleteTextures(1, &cad_tex_); cad_tex_ = 0; }
    if (!mesh.texture_path.empty() && !tex_verts.empty())
        cad_tex_ = load_texture_2d(mesh.texture_path);

    if (!solid.empty())
        setup_lit_vao(vao_cad_, vbo_cad_, solid);
    cad_solid_verts_ = solid.size();

    if (!tex_verts.empty())
        setup_lit_vao(vao_cad_tex_, vbo_cad_tex_, tex_verts);
    cad_tex_verts_ = tex_verts.size();

    cad_tri_count_ = (cad_solid_verts_ + cad_tex_verts_) / 3;
    cad_loaded_ = true;
    return true;
}

void Viewport3D::ensure_fbo(int w, int h)
{
    if (w < 64) w = 64;
    if (h < 64) h = 64;
    if (w == fbo_w_ && h == fbo_h_ && fbo_) return;

    if (fbo_) pglDeleteFramebuffers(1, &fbo_);
    if (fbo_tex_) pglDeleteTextures(1, &fbo_tex_);
    if (fbo_depth_) pglDeleteRenderbuffers(1, &fbo_depth_);

    fbo_w_ = w;
    fbo_h_ = h;
    pglGenTextures(1, &fbo_tex_);
    pglBindTexture(GL_TEXTURE_2D, fbo_tex_);
    pglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    pglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    pglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    pglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    pglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    pglGenRenderbuffers(1, &fbo_depth_);
    pglBindRenderbuffer(GL_RENDERBUFFER, fbo_depth_);
    pglRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);

    pglGenFramebuffers(1, &fbo_);
    pglBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    pglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fbo_tex_, 0);
    pglFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, fbo_depth_);
    pglBindFramebuffer(GL_FRAMEBUFFER, 0);
}

void Viewport3D::resize(int w, int h)
{
    ensure_fbo(w, h);
}

void Viewport3D::render(const glm::quat &board_rot, bool key_down[5], bool fel_active,
                        bool show_board_axes, bool show_sensor_axes,
                        bool use_cad_mesh)
{
    if (!fbo_) ensure_fbo(520, 520);
    pglBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    pglViewport(0, 0, fbo_w_, fbo_h_);
    pglEnable(GL_DEPTH_TEST);
    pglDisable(GL_BLEND);
    pglClearColor(0.08f, 0.10f, 0.13f, 1.0f);
    pglClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    float aspect = static_cast<float>(fbo_w_) / static_cast<float>(fbo_h_);
    glm::mat4 proj = glm::perspective(glm::radians(42.0f), aspect, 1.0f, 1000.0f);
    glm::mat4 view = glm::lookAt(
        glm::vec3{cam_pan.x, cam_pan.y, cam_distance},
        glm::vec3{cam_pan.x, cam_pan.y, 0.0f},
        glm::vec3{0.0f, 1.0f, 0.0f});
    glm::mat4 model = glm::mat4_cast(board_rot);
    glm::mat4 mvp = proj * view * model;

    pglUseProgram(prog_lit_);
    pglUniformMatrix4fv(u_mvp_lit_, 1, GL_FALSE, glm::value_ptr(mvp));
    pglUniformMatrix4fv(u_model_lit_, 1, GL_FALSE, glm::value_ptr(model));
    pglUniform3f(u_tint_lit_, 1.0f, 1.0f, 1.0f);
    pglUniform1i(u_use_tex_, 0);
    pglUniform1i(u_tex_, 0);

    if (use_cad_mesh && cad_loaded_) {
        if (cad_solid_verts_ > 0) {
            pglBindVertexArray(vao_cad_);
            pglDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(cad_solid_verts_));
        }
        if (cad_tex_verts_ > 0) {
            if (cad_tex_) {
                pglActiveTexture(GL_TEXTURE0);
                pglBindTexture(GL_TEXTURE_2D, cad_tex_);
                pglUniform1i(u_use_tex_, 1);
            }
            pglBindVertexArray(vao_cad_tex_);
            pglDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(cad_tex_verts_));
            pglUniform1i(u_use_tex_, 0);
            pglBindTexture(GL_TEXTURE_2D, 0);
        }
    } else {
        pglBindVertexArray(vao_box_);
        pglDrawArrays(GL_TRIANGLES, 0, box_vert_count_);

        pglBindVertexArray(vao_keys_);
        for (int i = 0; i < 6; ++i) {
            bool active = (i < 5) ? key_down[i] : fel_active;
            if (active) {
                glm::mat4 km = glm::translate(model, glm::vec3{0.8f, 0.0f, 0.0f});
                glm::mat4 kmvp = proj * view * km;
                pglUniformMatrix4fv(u_mvp_lit_, 1, GL_FALSE, glm::value_ptr(kmvp));
                pglUniform3f(u_tint_lit_, 1.35f, 1.85f, 2.2f);
            } else {
                pglUniformMatrix4fv(u_mvp_lit_, 1, GL_FALSE, glm::value_ptr(mvp));
                pglUniform3f(u_tint_lit_, 1.0f, 1.0f, 1.0f);
            }
            pglDrawArrays(GL_TRIANGLES, key_vert_offsets_[i], 36);
        }
    }

    if (show_board_axes || show_sensor_axes) {
        pglUseProgram(prog_line_);
        pglUniformMatrix4fv(u_mvp_line_, 1, GL_FALSE, glm::value_ptr(mvp));
        pglBindVertexArray(vao_axes_);
        pglLineWidth(2.0f);
        if (show_board_axes)
            pglDrawArrays(GL_LINES, 0, 6);
        if (show_sensor_axes && axes_vert_count_ > 6)
            pglDrawArrays(GL_LINES, 6, axes_vert_count_ - 6);
    }

    pglBindVertexArray(0);
    pglBindFramebuffer(GL_FRAMEBUFFER, 0);
}
