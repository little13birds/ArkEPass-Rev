#pragma once

#include <glm/glm.hpp>
#include <string>
#include <vector>

struct ObjVertex {
    glm::vec3 pos;
    glm::vec3 normal;
    glm::vec3 color;
    glm::vec2 uv{0.0f};
};

struct ObjMesh {
    std::vector<ObjVertex> vertices;          /* Untextured solid-color triangles */
    std::vector<ObjVertex> textured_vertices; /* Textured triangles (e.g. pcb_back silkscreen) */
    std::string texture_path;
    glm::vec3 min_bound{0.0f};
    glm::vec3 max_bound{0.0f};
    bool loaded = false;
};

bool load_obj_mesh(const std::string &obj_path, ObjMesh &out_mesh, std::string *err = nullptr);
