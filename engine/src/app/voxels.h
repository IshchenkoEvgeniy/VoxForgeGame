#pragma once

#include "vf/vf_api.h"

#include "core/types.h"
#include "world/edits.h"
#include "world/voxel_content.h"
#include "world/voxel_world.h"

#include <span>
#include <string>
#include <vector>

struct VfEngine;

namespace vf {

// The voxel world of an engine and what connects it to the tick (docs/architecture/04, ADR-041).
struct VoxelRuntime {
    VoxelRuntime() = default;
    VoxelRuntime(const VoxelRuntime&) = delete; // `world` refers to `channels`
    VoxelRuntime& operator=(const VoxelRuntime&) = delete;

    world::VoxelRegistry registry;
    world::ChannelRegistry channels;
    world::VoxelWorld world{channels};
    // Per phase: changes that the subscribers of this phase have not seen yet. A log is emptied when
    // its phase has run, so it covers one tick (or one pause: it is bounded by the touched chunks).
    world::ChangeLog logs[VF_PHASE_END_TICK + 1];
    world::EditApplier applier;
    u64 changed_total = 0;
    u64 not_loaded_total = 0;
    u64 next_warning_tick = 0;
};

// Largest box of one read (values) and of one fill (voxels).
constexpr i64 kMaxVoxelRead = i64{1} << 24;
constexpr i64 kMaxVoxelFill = i64{1} << 33;

// Loads voxel types from pack folders (--content). Before the game: its init looks states up.
bool load_voxel_content(VfEngine& e, std::span<const std::string> packs);

// Applies edit buffers in order. Only at sync points and in commands (main thread).
world::EditStats apply_voxel_edits(VfEngine& e, std::span<const world::EditBuffer* const> buffers);

// [min, max) to an inclusive box; an error for coordinates out of range and too large boxes. An
// empty box is valid.
bool voxel_box(const VfIBox& in, i64 max_volume, IBox* out, std::string* error);
// A value that the channel can hold (for core:blocks: a known state).
bool check_voxel_value(const VoxelRuntime& v, world::ChannelId channel, u32 value, std::string* error);

} // namespace vf
