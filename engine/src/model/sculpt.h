#pragma once

#include "core/math.h"
#include "core/types.h"
#include "voxel/volume.h"

#include <string_view>
#include <vector>

// Sculpt brushes (phase 3 E3.2; docs/architecture/11-voxel-editor.md, "Скульпт"). A stroke is a row
// of dabs; every dab reads the voxels around its centre and moves the surface by a distance that
// fades towards the edge of the brush. Voxels only move by whole steps, so each dab rounds with its
// own threshold (`first_dab` + its number): many weak dabs add up to a smooth shape instead of
// terraces. Deterministic, one thread.
namespace vf::model {

enum class SculptBrush : u8 { Draw, Clay, Smooth, Flatten, Inflate, Grab, Pinch, Crease, Count };
inline constexpr const char* kSculptBrushNames = "draw|clay|smooth|flatten|inflate|grab|pinch|crease";
bool parse_sculpt_brush(std::string_view s, SculptBrush* out);
const char* sculpt_brush_name(SculptBrush b);

inline constexpr f32 kMaxSculptRadius = 48.0f;
inline constexpr f32 kMaxSculptStrength = 8.0f;

struct SculptDesc {
    SculptBrush brush = SculptBrush::Draw;
    f32 radius = 6.0f; // 1..kMaxSculptRadius
    // Voxels the surface moves per dab in the centre of the brush; negative reverses draw, clay,
    // inflate, pinch and crease. Smooth: the number of passes. Grab ignores it.
    f32 strength = 1.0f;
    u16 color = 0; // of added voxels; 0: the colour of the nearest voxel
    u32 first_dab = 0;
    bool has_normal = false; // direction of draw, clay, flatten...; otherwise estimated per dab
    f32 normal[3] = {0, 1, 0};
};

// Centres of the dabs of a stroke: every point and, between points further apart than half a radius,
// steps of half a radius.
void sculpt_dabs(const IVec3* points, usize count, f32 radius, std::vector<IVec3>* out);
// Box a stroke may change (grab: from the first point to the last one).
IBox sculpt_box(IVec3 a, IVec3 b, f32 radius);
// Direction of the surface around `p`, from solid to empty; false if it has none (inside, in the air).
bool sculpt_normal(const voxel::Volume& v, IVec3 p, f32 radius, f32 out[3]);
// Returns the number of changed voxels (a voxel changed by several dabs counts each time).
u64 sculpt_stroke(voxel::Volume& v, const IVec3* points, usize count, const SculptDesc& desc);

} // namespace vf::model
