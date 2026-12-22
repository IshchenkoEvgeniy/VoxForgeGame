#include "app/voxels.h"

#include "app/engine.h"
#include "core/log.h"
#include "voxel/volume.h"

#include <format>

namespace vf {

bool load_voxel_content(VfEngine& e, std::span<const std::string> packs) {
    std::vector<world::ContentPack> loaded(packs.size());
    std::vector<std::string> errors;
    for (usize i = 0; i < packs.size(); ++i) {
        std::string error;
        if (!world::read_content_pack(packs[i], &loaded[i], &error)) {
            errors.push_back(error);
        }
    }
    if (errors.empty() && world::load_voxel_types(loaded, &e.voxels.registry, &errors)) {
        if (!packs.empty()) {
            VF_INFO("content", "{} content pack(s): {} voxel types, {} states", packs.size(),
                    e.voxels.registry.types().size(), e.voxels.registry.state_count());
        }
        return true;
    }
    for (const std::string& error : errors) {
        VF_ERROR("content", "{}", error);
    }
    return false;
}

world::EditStats apply_voxel_edits(VfEngine& e, std::span<const world::EditBuffer* const> buffers) {
    VoxelRuntime& v = e.voxels;
    world::EditApplier::LogTarget targets[world::EditApplier::kMaxLogs];
    usize count = 0;
    for (VfPhaseId phase = VF_PHASE_BEGIN_TICK; phase <= VF_PHASE_END_TICK; ++phase) {
        const u64 channels = e.systems.voxel_channels(phase);
        if (channels != 0) {
            targets[count++] = {&v.logs[phase], channels};
        } else {
            v.logs[phase].clear(); // the subscribers are gone (hot reload)
        }
    }
    const world::EditStats stats = v.applier.apply(v.world, buffers, {targets, count}, &e.jobs);
    v.changed_total += stats.changed;
    v.not_loaded_total += stats.not_loaded;
    return stats;
}

bool voxel_box(const VfIBox& in, i64 max_volume, IBox* out, std::string* error) {
    const i64 lo[3] = {in.min.x, in.min.y, in.min.z}, hi[3] = {in.max.x, in.max.y, in.max.z};
    f64 volume = 1;
    bool empty = false;
    for (int a = 0; a < 3; ++a) {
        if (lo[a] < -voxel::kCoordLimit || hi[a] > voxel::kCoordLimit) {
            *error =
                std::format("box coordinates must lie in {}..{}", -voxel::kCoordLimit, voxel::kCoordLimit);
            return false;
        }
        empty = empty || hi[a] <= lo[a];
        volume *= static_cast<f64>(hi[a] - lo[a]);
    }
    if (empty) {
        *out = IBox::none();
        return true;
    }
    if (volume > static_cast<f64>(max_volume)) {
        *error = std::format("the box has {:.0f} voxels, the limit is {}: split it", volume, max_volume);
        return false;
    }
    *out = {{in.min.x, in.min.y, in.min.z}, {in.max.x - 1, in.max.y - 1, in.max.z - 1}};
    return true;
}

bool check_voxel_value(const VoxelRuntime& v, world::ChannelId channel, u32 value, std::string* error) {
    if (channel == world::kBlocks) {
        if (value >= v.registry.state_count()) {
            *error = std::format("{} is not a voxel state (there are {})", value, v.registry.state_count());
            return false;
        }
        return true;
    }
    const world::ChannelDesc& c = v.channels[channel];
    if (value > c.max_value()) {
        *error = std::format("value {} does not fit into channel '{}' ({} bits)", value, c.name, c.bits);
        return false;
    }
    return true;
}

} // namespace vf
