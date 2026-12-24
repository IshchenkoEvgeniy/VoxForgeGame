#pragma once

#include "vf/vf_api.h"

#include "core/math.h"
#include "core/types.h"
#include "world/cells.h"
#include "world/collision.h"
#include "world/voxel_world.h"

// Bodies against voxels (docs/architecture/06, "Физика"; ADR-057): an upright box that slides along
// what it meets. Pure functions of the world and the arguments: any number of threads.
namespace vf::physics {

using world::Cells;

struct Move {
    VfDVec3 pos;    // feet, in the middle
    VfVec3 vel;     // metres per second
    u32 flags = 0;  // VF_BODY_*: of the last tick on input, of this one on output
    f32 landed = 0; // speed downwards it hit the ground with; 0: it did not fall this tick
};

// One tick: gravity, the way of `dt` seconds along Y, X and Z, steps, ladders.
void move_body(Cells& cells, const VfBody& body, f32 dt, Move* m);

// The box of the body at `pos` overlaps something solid (unloaded chunks count).
bool overlaps(Cells& cells, const VfDVec3& pos, f32 width, f32 height);

struct RayHit {
    IVec3 voxel{};
    u32 state = 0;
    u32 face = 6; // mesh::Face (+X -X +Y -Y +Z -Z); 6: the ray starts inside
    f64 distance = 0;
};
// The first block along the ray by its real shape: over a slab, past a door that stands open. `dir`
// needs no unit length; distances are in metres. Chunks that are not loaded are passed.
bool cast_blocks(Cells& cells, const VfDVec3& origin, const VfVec3& dir, f64 max, RayHit* hit);

// Where the ray enters the box; false: it misses it or `max` is nearer.
bool cast_box(const f64 origin[3], const f64 dir[3], const f64 lo[3], const f64 hi[3], f64 max, f64* distance,
              u32* face);

} // namespace vf::physics
