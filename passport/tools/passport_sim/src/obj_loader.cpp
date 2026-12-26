#include "obj_loader.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <unordered_map>

namespace {
struct MtlInfo {
    glm::vec3 kd{0.7f, 0.72f, 0.75f};
    std::string map_kd;
};

std::string dir_of(const std::string &path)
{
    size_t s = path.find_last_of("/\\");
    return s == std::string::npos ? "" : path.substr(0, s + 1);
}

std::string trim(std::string s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.erase(s.begin());
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.pop_back();
    return s;
}

std::unordered_map<std::string, MtlInfo> parse_mtl(const std::string &mtl_path)
{
    std::unordered_map<std::string, MtlInfo> mats;
    std::ifstream f(mtl_path);
    if (!f) return mats;
    std::string line, cur;
    while (std::getline(f, line)) {
        std::istringstream iss(line);
        std::string tok;
        iss >> tok;
        if (tok == "newmtl") {
            iss >> cur;
            if (!cur.empty()) mats[cur] = MtlInfo{};
        } else if (tok == "Kd" && !cur.empty()) {
            float r = 0.7f, g = 0.7f, b = 0.7f;
            if (iss >> r >> g >> b)
                mats[cur].kd = glm::vec3{r, g, b};
        } else if (tok == "map_Kd" && !cur.empty()) {
            std::string tex;
            std::getline(iss, tex);
            mats[cur].map_kd = trim(tex);
        }
    }
    return mats;
}

bool parse_idx(const std::string &s, int &vi, int &ti, int &ni)
{
    vi = 0;
    ti = 0;
    ni = 0;
    size_t p1 = s.find('/');
    if (p1 == std::string::npos) {
        vi = std::stoi(s);
        return true;
    }
    vi = std::stoi(s.substr(0, p1));
    size_t p2 = s.find('/', p1 + 1);
    if (p2 == std::string::npos) {
        if (p1 + 1 < s.size())
            ti = std::stoi(s.substr(p1 + 1));
    } else {
        if (p2 > p1 + 1)
            ti = std::stoi(s.substr(p1 + 1, p2 - p1 - 1));
        if (p2 + 1 < s.size())
            ni = std::stoi(s.substr(p2 + 1));
    }
    return true;
}
} // namespace

bool load_obj_mesh(const std::string &obj_path, ObjMesh &out_mesh, std::string *err)
{
    out_mesh = ObjMesh{};
    std::ifstream f(obj_path);
    if (!f) {
        if (err) *err = "Cannot open OBJ: " + obj_path;
        return false;
    }

    const std::string base = dir_of(obj_path);
    std::unordered_map<std::string, MtlInfo> mats;
    std::vector<glm::vec3> positions;
    std::vector<glm::vec2> uvs;
    std::vector<glm::vec3> normals;
    glm::vec3 cur_color{0.72f, 0.75f, 0.79f};
    bool cur_textured = false;

    std::string line;
    while (std::getline(f, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream iss(line);
        std::string tok;
        iss >> tok;
        if (tok == "mtllib") {
            std::string mtl;
            std::getline(iss, mtl);
            auto loaded_mats = parse_mtl(base + trim(mtl));
            mats.insert(loaded_mats.begin(), loaded_mats.end());
        } else if (tok == "usemtl") {
            std::string name;
            iss >> name;
            auto it = mats.find(name);
            if (it != mats.end()) {
                cur_color = it->second.kd;
                cur_textured = !it->second.map_kd.empty();
                if (cur_textured && out_mesh.texture_path.empty())
                    out_mesh.texture_path = base + it->second.map_kd;
            } else {
                cur_color = glm::vec3{0.72f, 0.75f, 0.79f};
                cur_textured = false;
            }
        } else if (tok == "v") {
            glm::vec3 p{};
            if (iss >> p.x >> p.y >> p.z)
                positions.push_back(p);
        } else if (tok == "vt") {
            glm::vec2 uv{};
            if (iss >> uv.x >> uv.y)
                uvs.push_back(uv);
        } else if (tok == "vn") {
            glm::vec3 n{};
            if (iss >> n.x >> n.y >> n.z)
                normals.push_back(n);
        } else if (tok == "f") {
            struct FaceIdx { int vi, ti, ni; };
            std::vector<FaceIdx> face;
            std::string item;
            while (iss >> item) {
                int vi = 0, ti = 0, ni = 0;
                try {
                    parse_idx(item, vi, ti, ni);
                } catch (...) {
                    continue;
                }
                if (vi < 0) vi = static_cast<int>(positions.size()) + 1 + vi;
                if (ti < 0) ti = static_cast<int>(uvs.size()) + 1 + ti;
                if (ni < 0) ni = static_cast<int>(normals.size()) + 1 + ni;
                if (vi >= 1 && vi <= static_cast<int>(positions.size())) {
                    face.push_back({
                        vi - 1,
                        (ti >= 1 && ti <= static_cast<int>(uvs.size())) ? ti - 1 : -1,
                        (ni >= 1 && ni <= static_cast<int>(normals.size())) ? ni - 1 : -1
                    });
                }
            }
            std::vector<ObjVertex> &dst = cur_textured ? out_mesh.textured_vertices : out_mesh.vertices;
            for (size_t i = 1; i + 1 < face.size(); ++i) {
                const auto &a = face[0];
                const auto &b = face[i];
                const auto &c = face[i + 1];
                glm::vec3 pa = positions[a.vi];
                glm::vec3 pb = positions[b.vi];
                glm::vec3 pc = positions[c.vi];
                glm::vec3 fn = glm::cross(pb - pa, pc - pa);
                float fl = glm::length(fn);
                fn = fl > 1e-8f ? fn / fl : glm::vec3{0.0f, 0.0f, 1.0f};
                dst.push_back({pa, a.ni >= 0 ? normals[a.ni] : fn, cur_color, a.ti >= 0 ? uvs[a.ti] : glm::vec2{0.0f}});
                dst.push_back({pb, b.ni >= 0 ? normals[b.ni] : fn, cur_color, b.ti >= 0 ? uvs[b.ti] : glm::vec2{0.0f}});
                dst.push_back({pc, c.ni >= 0 ? normals[c.ni] : fn, cur_color, c.ti >= 0 ? uvs[c.ti] : glm::vec2{0.0f}});
            }
        }
    }

    if (out_mesh.vertices.empty() && out_mesh.textured_vertices.empty()) {
        if (err) *err = "OBJ contains no triangles";
        return false;
    }

    const ObjVertex &first = !out_mesh.vertices.empty() ? out_mesh.vertices[0] : out_mesh.textured_vertices[0];
    out_mesh.min_bound = first.pos;
    out_mesh.max_bound = first.pos;
    for (const auto &v : out_mesh.vertices) {
        out_mesh.min_bound = glm::min(out_mesh.min_bound, v.pos);
        out_mesh.max_bound = glm::max(out_mesh.max_bound, v.pos);
    }
    for (const auto &v : out_mesh.textured_vertices) {
        out_mesh.min_bound = glm::min(out_mesh.min_bound, v.pos);
        out_mesh.max_bound = glm::max(out_mesh.max_bound, v.pos);
    }
    out_mesh.loaded = true;
    return true;
}
