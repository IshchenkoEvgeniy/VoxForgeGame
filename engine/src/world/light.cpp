#include "world/light.h"

#include "world/voxel_registry.h"

#include <algorithm>
#include <cstring>

namespace vf::world {
namespace {

constexpr i32 kSide = 64, kMargin = 16; // region around the chunk
constexpr u32 kVolume = 64 * 64 * 64;
constexpr u32 kStepX = 1, kStepZ = 64, kStepY = 64 * 64;
constexpr u8 kOpaque = 255;

// Light runs from the queued voxels until nothing gets brighter. The outermost layer is opaque, so no
// step leaves the region.
void spread(const u8* cost, u8* level, std::vector<u32>& queue) {
    constexpr u32 kSteps[6] = {kStepX, 0u - kStepX, kStepZ, 0u - kStepZ, kStepY, 0u - kStepY};
    for (usize head = 0; head < queue.size(); ++head) {
        const u32 at = queue[head];
        const i32 l = level[at];
        for (const u32 step : kSteps) {
            const u32 n = at + step;
            const i32 v = l - cost[n];
            if (v > level[n]) {
                level[n] = static_cast<u8>(v);
                if (v > 1) {
                    queue.push_back(n);
                }
            }
        }
    }
    queue.clear();
}

} // namespace

std::vector<LightTraits> light_traits(const VoxelRegistry& registry) {
    std::vector<LightTraits> out(registry.state_count());
    for (u32 s = 0; s < out.size(); ++s) {
        const VoxelState state = static_cast<VoxelState>(s);
        const u8 filter = registry.light_filter(state);
        out[s].cost = s == 0 ? u8{1} : filter >= 15 ? kOpaque : std::max(filter, u8{1});
        out[s].holds = s != 0 && filter != 0;
        std::copy(std::begin(registry.type_of(state).light), std::end(registry.type_of(state).light),
                  out[s].emit);
    }
    return out;
}

bool compute_light(const voxel::Brick* const (&around)[27], const i32* roof,
                   const std::vector<LightTraits>& traits, LightScratch* s, u16* out) {
    s->states.assign(kVolume, 0);
    s->cost.resize(kVolume);
    s->level.resize(kVolume);
    // Deep in the rock no sky reaches the region and mostly nothing glows: known without a look at the
    // voxels.
    bool emits = false;
    const auto emitter = [&](u16 v) {
        return (traits[v].emit[0] | traits[v].emit[1] | traits[v].emit[2]) != 0;
    };
    for (i32 i = 0; i < 27 && !emits; ++i) {
        const voxel::Brick* b = around[i];
        if (!b || b->empty()) {
            continue;
        }
        u16 uniform = 0;
        emits = b->mode() == voxel::Brick::Mode::Paletted
                    ? std::any_of(b->palette().begin(), b->palette().end(), emitter)
                : b->uniform_value(&uniform) ? emitter(uniform)
                                             : true;
    }
    const bool sky = std::any_of(roof, roof + 4096, [](i32 r) { return r < kSide - kMargin; });
    if (!emits && !sky) {
        out[0] = 0;
        return true;
    }
    bool all_air = true;
    for (i32 i = 0; i < 27; ++i) {
        const voxel::Brick* b = around[i];
        if (!b || b->empty()) {
            continue;
        }
        all_air = false;
        const i32 o[3] = {(i % 3 - 1) * 32 + kMargin, (i / 9 - 1) * 32 + kMargin,
                          (i / 3 % 3 - 1) * 32 + kMargin};
        const i32 x0 = std::max(o[0], 0), x1 = std::min(o[0] + 32, kSide);
        for (i32 y = std::max(o[1], 0); y < std::min(o[1] + 32, kSide); ++y) {
            for (i32 z = std::max(o[2], 0); z < std::min(o[2] + 32, kSide); ++z) {
                b->read_row(voxel::local_index(static_cast<u32>(x0 - o[0]), static_cast<u32>(y - o[1]),
                                               static_cast<u32>(z - o[2])),
                            static_cast<u32>(x1 - x0),
                            &s->states[static_cast<usize>(x0 + z * 64 + y * 4096)]);
            }
        }
    }
    if (all_air && std::all_of(roof, roof + 4096, [](i32 r) { return r <= -kMargin; })) {
        out[0] = 15;
        return true;
    }
    for (u32 i = 0; i < kVolume; ++i) {
        s->cost[i] = traits[s->states[i]].cost;
    }
    std::fill_n(s->cost.begin(), kStepY, kOpaque); // the outermost layer
    std::fill_n(s->cost.end() - kStepY, kStepY, kOpaque);
    for (u32 y = 0; y < kVolume; y += kStepY) {
        std::fill_n(&s->cost[y], 64, kOpaque);
        std::fill_n(&s->cost[y + 63 * kStepZ], 64, kOpaque);
        for (u32 z = 0; z < kStepY; z += kStepZ) {
            s->cost[y + z] = s->cost[y + z + 63] = kOpaque;
        }
    }

    // Sky: 15 all the way down to the first voxel that holds light back, then it spreads.
    u8 lit[4096]; // region height from which a column has 15
    for (u32 c = 0; c < 4096; ++c) {
        lit[c] = static_cast<u8>(std::clamp(roof[c] + kMargin, 0, kSide));
    }
    for (u32 y = 0; y < static_cast<u32>(kSide); ++y) { // layer by layer: the order of the memory
        u8* level = &s->level[y * kStepY];
        for (u32 c = 0; c < 4096; ++c) {
            level[c] = y >= lit[c] ? u8{15} : u8{0};
        }
    }
    s->queue.clear();
    for (u32 c = 0; c < 4096; ++c) {
        const u32 x = c & 63, z = c >> 6;
        if (x == 0 || x == 63 || z == 0 || z == 63 || lit[c] >= kSide) {
            continue;
        }
        const i32 beside =
            std::max({i32{lit[c - 1]}, i32{lit[c + 1]}, i32{lit[c - 64]}, i32{lit[c + 64]}, lit[c] + 1});
        for (i32 y = std::max(i32{lit[c]}, 1); y < std::min(beside, kSide - 1);
             ++y) { // not from the edge layer
            s->queue.push_back(c + static_cast<u32>(y) * kStepY);
        }
    }
    spread(s->cost.data(), s->level.data(), s->queue);
    const auto collect = [&](u32 shift) {
        for (i32 y = -2; y < 34; ++y) {
            for (i32 z = -2; z < 34; ++z) {
                const u8* row =
                    &s->level[static_cast<usize>((-2 + kMargin) + (z + kMargin) * 64 + (y + kMargin) * 4096)];
                u16* dst = out + light_index(-2, y, z);
                for (u32 k = 0; k < kLightSide; ++k) {
                    dst[k] = static_cast<u16>((shift == 0 ? 0 : dst[k]) | row[k] << shift);
                }
            }
        }
    };
    collect(0);
    s->glows.clear();
    for (u32 i = 0; i < kVolume && emits; ++i) {
        if (s->states[i] != 0 && emitter(s->states[i])) {
            s->glows.push_back(i);
        }
    }
    for (u32 c = 0; c < 3 && !s->glows.empty(); ++c) {
        std::fill(s->level.begin(), s->level.end(), u8{0});
        for (const u32 i : s->glows) {
            const u8 v = traits[s->states[i]].emit[c];
            if (v != 0) {
                s->level[i] = v;
                const u32 x = i & 63, z = i >> 6 & 63, y = i >> 12;
                if (x != 0 && x != 63 && z != 0 && z != 63 && y != 0 && y != 63) {
                    s->queue.push_back(i);
                }
            }
        }
        spread(s->cost.data(), s->level.data(), s->queue);
        collect(4 * (c + 1));
    }
    const u32 n = kLightSide * kLightSide * kLightSide;
    return std::all_of(out + 1, out + n, [&](u16 v) { return v == out[0]; });
}

} // namespace vf::world
