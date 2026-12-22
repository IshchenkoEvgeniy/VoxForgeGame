#pragma once

#include "core/types.h"
#include "model/model.h"

#include <string>

// Export of a model as a polygon mesh (phase 3 E3.3; ADR-048): glTF 2.0 (.glb, or .gltf with the data
// embedded) and OBJ + MTL. Only visible parts, with their modifiers applied (call model::evaluate
// first). Greedy quads of the viewport mesher, in metres (voxel_size), Y up, front to +Z as in glTF.
//
// glTF: one node per part (parents kept, offsets as translations), colours from one palette texture
// with nearest sampling, one material per kind of palette material (diffuse, metal, glass, emissive
// with its roughness and strength). Bones are nodes too: a part hangs rigidly under the bone it follows.
// Every clip is an animation with a key on every frame; frame-by-frame parts are switched by the scale
// of a node of their own; clip events and the loop mode go into the animation's extras. OBJ: one object per
// part, one material per colour.
namespace vf::model {

struct MeshStats {
    u64 parts = 0, quads = 0;
    u64 bones = 0, clips = 0; // glTF
};

bool export_gltf(const Model& m, bool binary, std::string* out, MeshStats* stats, std::string* error);
// `mtl_name`: file name of the material library written next to the .obj.
bool export_obj(const Model& m, std::string_view mtl_name, std::string* obj, std::string* mtl,
                MeshStats* stats, std::string* error);

} // namespace vf::model
