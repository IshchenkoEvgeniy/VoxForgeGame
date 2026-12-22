#pragma once

#include "core/math.h"
#include "core/types.h"

#include <vector>

namespace vf::model {

struct Model;

// Two parts that show different colours on the same visible face: which one is seen changes from
// pixel to pixel and flickers. Faces hidden inside the model do not count (joints overlap there on
// purpose), nor do parts that are never shown together (frame-by-frame animation).
struct Overlap {
    u32 a = 0, b = 0; // part ids, in outliner order
    u64 voxels = 0;   // cells with such a face
    IVec3 sample{};   // one of them, model coordinates
};

// Parts at rest, with the results of their modifiers (model::evaluate first).
std::vector<Overlap> find_overlaps(const Model& m);

} // namespace vf::model
