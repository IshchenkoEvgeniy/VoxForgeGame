#pragma once

#include "core/types.h"
#include "model/image.h"

#include <string>
#include <string_view>
#include <vector>

// Foreign triangle meshes for voxelization (phase 3 E3.3): glTF 2.0 (.gltf, .glb through cgltf) and
// OBJ + MTL. Skins and animations are ignored (rest pose); node transforms are applied. Files are
// not trusted: every index is checked, sizes are bounded, errors name the file.
namespace vf::model {

struct MeshVertex {
    f64 p[3];
    f32 uv[2];
    f32 color[3]; // linear, multiplies the material
};

struct MeshMaterial {
    f32 color[4] = {1, 1, 1, 1}; // linear factor, alpha
    i32 image = -1;              // sRGB texture multiplied by `color`
    bool repeat = true;          // texture coordinates wrap (otherwise they are clamped)
    f32 cutoff = 0;              // > 0: parts of the surface with a lower alpha are holes
};

struct MeshTriangle {
    MeshVertex v[3];
    u32 material = 0; // index into TriMesh::materials
};

struct MeshObject {
    std::string name;
    std::vector<MeshTriangle> triangles;
};

struct TriMesh {
    std::string name;
    std::vector<MeshObject> objects; // never empty ones
    std::vector<MeshMaterial> materials;
    std::vector<Image> images;

    usize triangle_count() const;
    // Colour of a surface point as packed sRGB with alpha.
    u32 sample(const MeshTriangle& t, const f32 weights[3]) const;
};

constexpr usize kMaxTriangles = 4u << 20;

bool is_mesh_path(std::string_view path); // .gltf, .glb, .obj
bool load_mesh(std::string_view path, TriMesh* out, std::string* error);
// The same from memory; `path` gives the format and the folder of the files it refers to.
bool parse_mesh(std::string_view path, std::string_view data, TriMesh* out, std::string* error);

} // namespace vf::model
