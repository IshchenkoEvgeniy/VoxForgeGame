#pragma once

#include "vf/vf_api.h"

#include "core/types.h"

struct VfEngine;

namespace vf {

// core:physics: moves entities with core:body (docs/architecture/06, "Физика"). Registered together
// with the other core:* systems.
VfResult body_system(VfSystemCtx* ctx, const VfIter* it, void*);

// The first thing on the ray; false and kind NONE when there is nothing. The query is valid: checked
// by rays_cast and physics.raycast. Reads the search index: the positions at the start of the tick.
bool cast_ray(const VfEngine& e, const VfRayQuery& q, VfRayHit* hit);

VfVec3 look_direction(f32 yaw, f32 pitch); // of core:look

} // namespace vf
