#include "render/entity_meshes.h"

#include "core/log.h"
#include "render/world_meshes.h"

#include <algorithm>
#include <cstring>

namespace vf::render {
namespace {

struct Brick { // shaders/entity.slang
    f32 rows[3][4];
    i32 origin[3];
    u32 base;
    u64 light;
    u32 light_value;
    u32 palette;
    i32 chunk[3];
    u32 layer;
    u32 tint;
    u32 pad[3];
};
static_assert(sizeof(Brick) == 112);

struct Push {
    u64 frame, bricks, arena, palette, shadows;
};

bool ensure(const Gpu& gpu, HostBuffer* b, usize bytes) {
    if (b->size >= bytes) {
        return true;
    }
    b->destroy(gpu); // the slot's previous frame is done
    std::string error;
    if (!b->create(gpu, std::max<usize>(bytes * 2, 4096), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &error)) {
        VF_WARN("render", "entities: {}", error);
        return false;
    }
    return true;
}

} // namespace

void EntityMeshes::shutdown(const Gpu& gpu) {
    if (m_ready) {
        m_meshes.shutdown(gpu);
        m_ready = false;
    }
    for (Slot& s : m_slots) {
        s.palette.destroy(gpu);
        s.palette_revision = 0;
        s.palette_size = 0;
        s.bricks.destroy(gpu);
        s.shadows.destroy(gpu);
    }
    m_revision = 0;
}

// Only what is new: a figure in other colours adds a few hundred bytes.
bool EntityMeshes::upload_palette(const Gpu& gpu, const EntityScene& scene, Slot& s) {
    const VkDeviceAddress before = s.palette.address;
    if (!ensure(gpu, &s.palette, std::max<usize>(scene.palette.size_bytes(), 8))) {
        s.palette_size = 0;
        return false;
    }
    if (s.palette.address != before || s.palette_revision != scene.palette_revision ||
        s.palette_size > scene.palette.size()) {
        s.palette_size = 0;
    }
    if (const usize from = s.palette_size; from < scene.palette.size()) {
        const usize bytes = (scene.palette.size() - from) * sizeof(u32);
        std::memcpy(s.palette.mapped + from * sizeof(u32), scene.palette.data() + from, bytes);
        s.palette.flush(gpu, from * sizeof(u32), bytes);
    }
    s.palette_size = scene.palette.size();
    s.palette_revision = scene.palette_revision;
    return true;
}

void EntityMeshes::prepare(const Gpu& gpu, const EntityScene& scene, const WorldMeshes& world, IVec3 anchor,
                           u32 slot, bool all, jobs::Pool& pool, u64 frame, u64 completed) {
    m_draws.clear();
    m_shadow_count = 0;
    m_stats = {};
    if (scene.parts.empty()) {
        return;
    }
    std::string error;
    if (!m_ready) {
        m_ready = m_meshes.init(gpu, &error);
        if (!m_ready) {
            VF_WARN("render", "entities: {}", error);
            return;
        }
    }
    // Meshed once; afterwards there is nothing to look for.
    const bool fresh = scene.revision != m_revision;
    m_revision = scene.revision;
    for (int i = 0; (fresh && i == 0) || m_meshes.stats().pending != 0 || m_meshes.draws().empty(); ++i) {
        m_meshes.update_sources(gpu, scene.sources, scene.revision, pool, frame, completed);
        if (!all || i == 256) {
            break;
        }
    }

    const u32 sources = static_cast<u32>(scene.sources.size());
    m_first.assign(sources + 1, 0);
    for (const EntityPart& p : scene.parts) {
        ++m_first[p.source + 1];
    }
    for (u32 i = 0; i < sources; ++i) {
        m_first[i + 1] += m_first[i];
    }
    m_order.resize(scene.parts.size());
    std::vector<u32>& next = m_first; // shifted by one while it fills
    for (u32 i = 0; i < scene.parts.size(); ++i) {
        m_order[next[scene.parts[i].source]++] = i;
    }
    usize total = 0;
    const auto range = [&](u32 source) { // after the filling next[s] is the end of s
        const u32 begin = source == 0 ? 0 : next[source - 1];
        return std::pair{begin, next[source] - begin};
    };
    for (const BrickDraw& d : m_meshes.draws()) {
        total += range(d.part - 1).second;
    }
    Slot& s = m_slots[slot];
    if (total == 0 || !ensure(gpu, &s.bricks, total * sizeof(Brick)) ||
        !ensure(gpu, &s.shadows, std::max<usize>(1, scene.shadows.size()) * sizeof(EntityShadow)) ||
        !upload_palette(gpu, scene, s)) {
        return;
    }
    const IVec3 shift = scene.origin - anchor;
    const f32 move[3] = {static_cast<f32>(shift.x), static_cast<f32>(shift.y), static_cast<f32>(shift.z)};
    auto* out = reinterpret_cast<Brick*>(s.bricks.mapped);
    u32 at = 0;
    for (const BrickDraw& d : m_meshes.draws()) {
        const auto [begin, count] = range(d.part - 1);
        u32 quads = 0;
        for (const u32 n : d.face_count) {
            quads += n;
        }
        if (count == 0 || quads == 0) {
            continue;
        }
        m_draws.push_back({quads * 6, count, at});
        m_stats.quads += u64{quads} * count;
        for (u32 i = begin; i < begin + count; ++i) {
            const EntityPart& p = scene.parts[m_order[i]];
            const IVec3 chunk = world::VoxelWorld::chunk_of(p.cell);
            Brick b{};
            std::memcpy(b.rows, p.to.m, sizeof(b.rows));
            for (int r = 0; r < 3; ++r) {
                b.rows[r][3] += move[r];
            }
            b.origin[0] = d.origin.x, b.origin[1] = d.origin.y, b.origin[2] = d.origin.z;
            b.base = d.base;
            world.light_of(chunk, &b.light, &b.light_value);
            b.palette = p.palette;
            b.tint = p.tint;
            b.layer = p.layer | (p.casts ? 0 : 1u << 31);
            b.chunk[0] = chunk.x * 32 - anchor.x;
            b.chunk[1] = chunk.y * 32 - anchor.y;
            b.chunk[2] = chunk.z * 32 - anchor.z;
            std::memcpy(&out[at++], &b, sizeof(b));
        }
    }
    s.bricks.flush(gpu, 0, usize{at} * sizeof(Brick));
    auto* shadows = reinterpret_cast<EntityShadow*>(s.shadows.mapped);
    for (EntityShadow q : scene.shadows) {
        for (int r = 0; r < 3; ++r) {
            q.corner[r] += move[r];
        }
        std::memcpy(&shadows[m_shadow_count++], &q, sizeof(q));
    }
    s.shadows.flush(gpu, 0, usize{m_shadow_count} * sizeof(EntityShadow));
    m_stats.parts = static_cast<u32>(scene.parts.size());
    m_stats.draws = static_cast<u32>(m_draws.size()) + (m_shadow_count != 0 ? 1 : 0);
}

void EntityMeshes::draw_casters(VkCommandBuffer cmd, VkPipelineLayout layout, VkShaderStageFlags stages,
                                VkPipeline p, u64 world_frame, u32 slot) const {
    if (m_draws.empty()) {
        return;
    }
    const Push push{world_frame, m_slots[slot].bricks.address, m_meshes.arena_address(),
                    m_slots[slot].palette.address, m_slots[slot].shadows.address};
    vkCmdPushConstants(cmd, layout, stages, 0, sizeof(push), &push);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    for (const Draw& d : m_draws) {
        vkCmdDraw(cmd, d.vertices, d.instances, 0, d.first);
    }
}

void EntityMeshes::draw(VkCommandBuffer cmd, VkPipelineLayout layout, VkShaderStageFlags stages,
                        const Pipelines& p, u64 world_frame, u32 slot) const {
    if (m_draws.empty()) {
        return;
    }
    const Push push{world_frame, m_slots[slot].bricks.address, m_meshes.arena_address(),
                    m_slots[slot].palette.address, m_slots[slot].shadows.address};
    vkCmdPushConstants(cmd, layout, stages, 0, sizeof(push), &push);
    if (m_shadow_count != 0) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.shadows);
        vkCmdDraw(cmd, m_shadow_count * 6, 1, 0, 0);
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.models);
    for (const Draw& d : m_draws) {
        vkCmdDraw(cmd, d.vertices, d.instances, 0, d.first);
    }
}

} // namespace vf::render
