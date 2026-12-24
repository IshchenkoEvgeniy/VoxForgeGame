#pragma once

#include "core/math.h"
#include "core/types.h"
#include "world/light.h"
#include "world/voxel_world.h"

#include <array>
#include <span>
#include <vector>

namespace vf::world {

// The light of single voxels, the same values as compute_light, without keeping any (docs/architecture/06,
// "Свет"; ADR-081): looks from the voxel outwards for the sky and for lamps, at most 14 steps. One object per
// batch of points: it holds pointers into chunks and must not outlive the call.
class LightProbe {
  public:
    LightProbe(const VoxelWorld& world, std::span<const LightTraits> traits);

    // sky, red, green, blue, 0..15 each. False and zeros: the voxel is not loaded. Chunks around it that are
    // not loaded count as air.
    bool read(IVec3 p, u8 out[4]);

  private:
    static constexpr i32 kReach = 14; // steps a light of 15 goes and still shows
    static constexpr usize kMaxColumns = 64, kMaxNear = 256, kMaxLamps = 64;
    struct Column { // the chunks with blocks above each other, from the top
        i32 x = 0, z = 0;
        std::vector<std::pair<i32, const voxel::Brick*>> bricks;
    };
    struct Lamp {
        IVec3 at;
        u8 emit[3];
    };
    struct Near { // a chunk that points were close to
        IVec3 chunk{};
        const voxel::Brick* brick = nullptr;
        u8 brightest[3] = {}; // of its lamps
        bool many = false;    // too many of them to list
        std::vector<Lamp> lamps;
    };
    const voxel::Brick* brick(IVec3 chunk) const;
    const Near& near(IVec3 chunk);
    const Column& column(i32 cx, i32 cz);
    bool open_above(IVec3 p, u32 cell); // the sky stands over it

    const VoxelWorld& m_world;
    std::span<const LightTraits> m_traits;
    std::vector<Column> m_columns;
    std::vector<Near> m_near;
    usize m_last = 0;
    // The 32³ voxels around the point, the point at 16, 16, 16.
    IVec3 m_base{};
    std::vector<u8> m_steps;                          // light lost on the way from the voxel to the point
    std::vector<i32> m_roof;                          // 32 x 32: lowest open height, or kUnknown
    std::array<std::vector<u16>, kReach + 1> m_queue; // by light lost
};

} // namespace vf::world
