#pragma once

#include "core/math.h"
#include "core/types.h"

#include <vector>

namespace vf::voxel {
class Brick;
class Volume;
} // namespace vf::voxel

// Binary greedy mesher of one 32³ brick (docs/architecture/05-rendering.md, "Мешинг чанков").
// Shared by the model editor viewport (phase 3, E1) and world chunks (phase 4).
//
// Input: the brick plus one voxel of padding from its neighbours, 34³ u16 values (index
// x + 34·z + 34²·y in padded coordinates, X fastest like a brick). Non-zero = opaque.
// Output: 8-byte quads (vertex pulling) grouped by face, and the padded occupancy bits that the
// fragment shader samples for AO. Faces merge only when their palette index is equal.
namespace vf::mesh {

constexpr i32 kPadded = 34;
constexpr u32 kPaddedVolume = kPadded * kPadded * kPadded; // 39304
constexpr u32 kOccupancyWords = (kPaddedVolume + 31) / 32; // 1229 u32: bit i = padded index i

constexpr u32 padded_index(u32 x, u32 y, u32 z) { // padded coordinates, 0..33
    return x + kPadded * (z + kPadded * y);
}

// Face directions: +X -X +Y -Y +Z -Z. Axis a = face / 2. Tangents (w runs along u, h along v):
// X: u=Y v=Z; Y: u=X v=Z; Z: u=X v=Y. The shader orients the triangles by the face sign.
enum Face : u32 { kPosX, kNegX, kPosY, kNegY, kPosZ, kNegZ };

// One quad, 8 bytes (chapter 05):
//   a: x:5 y:5 z:5 | w-1:5 | h-1:5 | face:3      (x y z: the voxel of the quad's min corner)
//   b: color:16 | flags:8 | reserved:8           (w along u, h along v)
struct Quad {
    u32 a = 0, b = 0;
};
constexpr Quad make_quad(u32 x, u32 y, u32 z, u32 w, u32 h, u32 face, u32 color) {
    return {x | y << 5 | z << 10 | (w - 1) << 15 | (h - 1) << 20 | face << 25, color};
}

struct BrickMesh {
    u32 occupancy[kOccupancyWords];
    std::vector<Quad> quads; // grouped by face: [face_start[f], face_start[f] + face_count[f])
    u32 face_start[6] = {};
    u32 face_count[6] = {};
    bool empty() const { return quads.empty(); }
};

// Scratch memory of the mesher: one per thread, reused (no allocations once warm).
struct Scratch {
    u16 voxels[kPaddedVolume];
    u16 brick[32 * 32 * 32];      // decoded centre brick
    u64 rows[kPadded * kPadded];  // [y][z]: opacity bits over x
    u32 planes[32 * 32];          // [layer][v]: bits over u, for one face direction
    u64 solid[kPadded * kPadded]; // like rows, without the see-through voxels
    std::vector<Quad> quads;      // for who sorts them afterwards
    std::vector<Quad> sides[7];
};

// Copies the brick at brick coordinates `brick` and its 1-voxel border into scratch.voxels.
void gather(const voxel::Volume& volume, IVec3 brick, Scratch* scratch);
// The same from the brick and its neighbours: around[(dy + 1) * 9 + (dz + 1) * 3 + dx + 1], nullptr =
// empty.
void gather(const voxel::Brick* const (&around)[27], Scratch* scratch);
// Meshes scratch.voxels into `out` (quads cleared first). `glass`: bit per voxel value (65536 bits),
// set = see-through: what stands behind glass keeps its faces, glass has none towards any voxel,
// and it casts no AO. nullptr: everything is opaque.
void mesh_brick(Scratch* scratch, BrickMesh* out, const u64* glass = nullptr);
// After mesh_brick with `glass`: which faces of the brick see each other through its open voxels.
// open[f] has a bit per face that can be reached from face f. Never too few.
void find_passages(const Scratch& scratch, u8 (&open)[6]);

} // namespace vf::mesh
