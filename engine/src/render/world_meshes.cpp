#include "render/world_meshes.h"

#include "vf/vf_api.h"

#include "blocks/world_blocks.h"
#include "core/log.h"
#include "jobs/pool.h"
#include "platform/platform.h"
#include "render/world_textures.h"
#include "voxel/brick.h"
#include "voxel/volume.h"
#include "world/voxel_world.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace vf::render {
namespace {

constexpr f32 kModelReach = 2; // metres a model may stick out of its chunk

constexpr u32 kPageWords = 16u << 20; // 64 MB
constexpr u32 kMaxPages = 24;         // 1.5 GB
constexpr i32 kSize = voxel::kBrickSize;
// Of a frame, for chunks that nobody has edited: a share of the last one, within these limits.
constexpr u64 kLeastBudgetNs = 1'000'000, kMostBudgetNs = 4'000'000;
constexpr u64 kPatienceNs = 400'000'000; // for neighbours that do not come
constexpr i64 kMaxGrid = 1 << 19;        // cells

const voxel::Brick* blocks_of(const world::VoxelWorld& w, IVec3 chunk) {
    const world::Chunk* c = w.resolve(w.find_chunk(chunk));
    const world::ChannelData* d = c ? c->channel(world::kBlocks) : nullptr;
    return d ? d->brick() : nullptr;
}

// The voxels of a chunk and its neighbours, kept as they are now.
void hold(const world::VoxelWorld& w, IVec3 chunk, std::shared_ptr<const world::ChannelData> (&held)[27],
          const voxel::Brick* (&around)[27]) {
    for (i32 i = 0; i < 27; ++i) {
        const world::Chunk* c = w.resolve(w.find_chunk(chunk + IVec3{i % 3 - 1, i / 9 - 1, i / 3 % 3 - 1}));
        held[i] = c ? c->share(world::kBlocks) : nullptr;
        around[i] = held[i] ? held[i]->brick() : nullptr;
    }
}

bool is_glass(const u64* glass, u16 v) {
    return (glass[v >> 6] >> (v & 63) & 1) != 0;
}

} // namespace

namespace {

// Lists the faces of block models among the voxels of a padded chunk and takes them out: the mesher
// sees only cubes.
void take_models(u16* vox, const blocks::WorldBlocks& blocks, const u64* model, const u64* glass,
                 const u64* plant, std::vector<mesh::Quad>* out /* 7: by side */,
                 std::vector<mesh::Quad>* plants) {
    constexpr i32 kStep[6] = {1, -1, 34 * 34, -34 * 34, 34, -34}; // mesh::Face
    const auto is_model = [model](u16 v) { return (model[v >> 6] >> (v & 63) & 1) != 0; };
    for (u32 y = 1; y <= 32; ++y) {
        for (u32 z = 1; z <= 32; ++z) {
            for (u32 x = 1; x <= 32; ++x) {
                const u32 at = x + 34 * (z + 34 * y);
                const u16 v = vox[at];
                if (v == 0 || !is_model(v)) {
                    continue;
                }
                const std::span<const blocks::WorldQuad> quads = blocks.quads(v);
                const u32 first = blocks.first_quad(v);
                const u32 cell = (x - 1) | (y - 1) << 5 | (z - 1) << 10;
                for (u32 q = 0; q < quads.size(); ++q) {
                    if (quads[q].cull < 6) {
                        const u16 n = vox[static_cast<i32>(at) + kStep[quads[q].cull]];
                        if (n != 0 && !is_glass(glass, n)) {
                            continue;
                        }
                    }
                    if ((plant[v >> 6] >> (v & 63) & 1) != 0) {
                        plants->push_back({cell, first + q});
                    } else {
                        out[quads[q].side].push_back({cell, first + q});
                    }
                }
            }
        }
    }
    for (u32 i = 0; i < 34 * 34 * 34; ++i) {
        vox[i] = is_model(vox[i]) ? u16{0} : vox[i];
    }
}

} // namespace

void mesh_lid(const u16* voxels, const u16* above, u32 y, const u64* glass, std::vector<mesh::Quad>* out) {
    out->clear();
    u32 rows[32];
    for (u32 z = 0; z < 32; ++z) {
        rows[z] = 0;
        for (u32 x = 0; x < 32; ++x) {
            const u16 v = voxels[z * 32 + x], n = above[z * 32 + x];
            // Hidden by the rule of mesh_brick: behind a solid one, or see-through behind anything.
            const bool hidden = v != 0 && n != 0 && (is_glass(glass, v) || !is_glass(glass, n));
            rows[z] |= static_cast<u32>(hidden) << x;
        }
    }
    for (u32 z = 0; z < 32; ++z) {
        while (rows[z] != 0) {
            const u32 x = static_cast<u32>(std::countr_zero(rows[z]));
            const u16 v = voxels[z * 32 + x];
            u32 w = 1, h = 1;
            while (x + w < 32 && (rows[z] >> (x + w) & 1) != 0 && voxels[z * 32 + x + w] == v) {
                ++w;
            }
            const u32 mask = static_cast<u32>(((u64{1} << w) - 1) << x);
            rows[z] &= ~mask;
            for (; z + h < 32 && (rows[z + h] & mask) == mask; ++h) {
                const u16* row = voxels + (z + h) * 32 + x;
                if (!std::all_of(row, row + w, [&](u16 q) { return q == v; })) {
                    break;
                }
                rows[z + h] &= ~mask;
            }
            out->push_back(mesh::make_quad(x, y, z, w, h, mesh::kPosY, v));
        }
    }
}

void WorldMeshes::shutdown(const Gpu& gpu) {
    drop_flights();
    for (auto& p : m_pages) {
        p->buffer.destroy(gpu);
    }
    m_pages.clear();
    for (Retired& r : m_retired) {
        r.buffer.destroy(gpu);
    }
    m_retired.clear();
    m_states.destroy(gpu);
    m_texels.destroy(gpu);
    m_quads.destroy(gpu);
    for (auto& maps : m_caster_slots) {
        for (Slot& s : maps) {
            s.items.destroy(gpu);
            s.commands.destroy(gpu);
        }
    }
    for (Slot& s : m_slots) {
        s.items.destroy(gpu);
        s.commands.destroy(gpu);
    }
    m_chunks.clear();
    m_world = nullptr;
}

void WorldMeshes::free_range(Range* r, u64 frame) {
    if (r->words != 0) {
        m_pages[r->page]->alloc.free_later(r->base, r->words, frame);
    }
    *r = Range{};
}

void WorldMeshes::clear(u64 frame) {
    ++m_revision;
    m_grid_old = true;
    for (auto& [key, e] : m_chunks) {
        free_range(&e.range, frame);
        free_range(&e.lid, frame);
        free_range(&e.models, frame);
        free_range(&e.fluid, frame);
        free_range(&e.light, frame);
    }
    drop_flights();
    m_dark.clear();
    m_dark_urgent.clear();
    m_roofs.clear();
    m_top_y = m_bottom_y = 0;
    m_chunks.clear();
    m_urgent.clear();
    m_waiting.clear();
    m_lid_changed.clear();
}

bool WorldMeshes::store(const Gpu& gpu, const u32* head, u32 head_words, const std::vector<mesh::Quad>& quads,
                        Range* out) {
    const u32 words = head_words + static_cast<u32>(quads.size()) * 2;
    for (u32 i = 0; i <= m_pages.size(); ++i) {
        if (i == m_pages.size()) {
            auto page = std::make_unique<Page>();
            std::string error = "the limit is reached";
            if (i == kMaxPages || !page->buffer.create(gpu, usize{kPageWords} * 4,
                                                       VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &error)) {
                if (!m_full) {
                    VF_ERROR("render", "no memory for more of the world ({} MB in use): {}",
                             usize{i} * kPageWords * 4 >> 20, error);
                }
                m_full = true;
                return false;
            }
            VkMemoryPropertyFlags where = 0;
            vmaGetAllocationMemoryProperties(gpu.allocator(), page->buffer.allocation, &where);
            m_stats.on_card = m_stats.on_card && (where & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0;
            page->alloc.reset(kPageWords);
            m_pages.push_back(std::move(page));
        }
        Page& p = *m_pages[i];
        const u32 base = p.alloc.alloc(words);
        if (base == ~0u) {
            continue;
        }
        u32* dst = reinterpret_cast<u32*>(p.buffer.mapped) + base;
        if (head_words != 0) {
            std::memcpy(dst, head, usize{head_words} * 4);
        }
        std::memcpy(dst + head_words, quads.data(), quads.size() * sizeof(mesh::Quad));
        p.dirty_lo = std::min(p.dirty_lo, base);
        p.dirty_hi = std::max(p.dirty_hi, base + words);
        *out = {i, base, words};
        return true;
    }
    return false;
}

bool WorldMeshes::load_looks(const Gpu& gpu, const WorldScene& scene, u64 frame) {
    std::vector<std::string> warnings;
    const WorldLooks looks = build_looks(*scene.registry, *scene.blocks, &warnings, scene.images);
    for (const std::string& w : warnings) {
        VF_WARN("render", "texture {}", w);
    }
    for (HostBuffer* b : {&m_states, &m_texels, &m_quads}) {
        if (b->buffer != VK_NULL_HANDLE) {
            m_retired.push_back({*b, frame});
            *b = HostBuffer{};
        }
    }
    const usize state_bytes = looks.states.size() * sizeof(StateLook);
    const usize texel_bytes = std::max<usize>(looks.texels.size(), 1) * 4;
    const usize quad_bytes = std::max<usize>(looks.quads.size(), 1) * sizeof(ModelQuad);
    std::string error;
    if (!m_states.create(gpu, state_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &error) ||
        !m_texels.create(gpu, texel_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &error) ||
        !m_quads.create(gpu, quad_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &error)) {
        VF_ERROR("render", "textures of the world: {}", error);
        return false;
    }
    std::memcpy(m_states.mapped, looks.states.data(), state_bytes);
    if (!looks.texels.empty()) {
        std::memcpy(m_texels.mapped, looks.texels.data(), texel_bytes);
    }
    if (!looks.quads.empty()) {
        std::memcpy(m_quads.mapped, looks.quads.data(), quad_bytes);
    }
    m_quads.flush(gpu, 0, quad_bytes);
    m_states.flush(gpu, 0, state_bytes);
    m_texels.flush(gpu, 0, texel_bytes);
    m_texture_size = looks.size;
    // The last mip of a picture is its average.
    const u32 stride = WorldLooks::layer_texels(looks.size);
    m_far_colors.assign(looks.states.size(), {});
    for (usize s = 0; s < looks.states.size(); ++s) {
        const StateLook& look = looks.states[s];
        for (usize i = 0; i < 2; ++i) {
            const u32 layer = look.face[i == 0 ? 2 : 0] & 0xFFFF;
            m_far_colors[s][i] =
                (layer == kNoLayer ? look.color : looks.texels[usize{layer + 1} * stride - 1]) & 0xFFFFFF;
        }
    }
    std::vector<u8> known(looks.states.size(), 0);
    for (const ModelQuad& q : looks.quads) { // of a block model: its first face up and its first one aside
        const u32 i = q.face == 2 ? 0 : 1;
        if (q.layer != kNoLayer && q.state < known.size() && (known[q.state] >> i & 1) == 0) {
            const u32 c = looks.texels[usize{q.layer + 1} * stride - 1] & 0xFFFFFF;
            known[q.state] |= static_cast<u8>(1u << i);
            m_far_colors[q.state][i] = c;
        }
    }
    m_glass = see_through_states(*scene.registry);
    m_thin.assign(m_glass.size(), 0);
    for (usize s = 0; s < looks.states.size(); ++s) {
        const u32 layer = looks.states[s].face[0] & 0xFFFF;
        const u32 alpha =
            (layer == kNoLayer ? looks.states[s].color : looks.texels[usize{layer + 1} * stride - 1]) >> 24;
        m_thin[s >> 6] |= u64{alpha < 128} << (s & 63);
    }
    m_traits = world::light_traits(*scene.registry);
    m_fluids = fluid_looks(*scene.registry);
    m_has_fluids =
        std::any_of(m_fluids.begin(), m_fluids.end(), [](const FluidLook& l) { return l.fluid != 0; });
    m_blocks = scene.blocks;
    m_model.assign(m_glass.size(), 0);
    m_plant.assign(m_glass.size(), 0);
    for (usize s = 0; s < looks.states.size(); ++s) {
        m_plant[s >> 6] |= u64{(looks.states[s].light & kLookPlant) != 0} << (s & 63);
    }
    for (u32 s = 0; s < scene.registry->state_count(); ++s) {
        m_model[s >> 6] |= u64{scene.blocks->has_model(s)} << (s & 63);
    }
    return true;
}

void WorldMeshes::update(const Gpu& gpu, const WorldScene& scene, IVec3 eye, bool all, jobs::Pool& pool,
                         u64 frame, u64 completed) {
    const u64 t0 = platform::now_ns();
    for (auto& p : m_pages) {
        p->alloc.release_until(completed);
    }
    std::erase_if(m_retired, [&](Retired& r) {
        if (r.frame > completed) {
            return false;
        }
        r.buffer.destroy(gpu);
        return true;
    });
    m_stats.meshed = m_stats.lit = 0;
    m_stats.light_ms = 0;
    m_frame = frame;
    const world::VoxelWorld& w = *scene.world;
    bool everything = scene.world->take_changes(&m_changed);
    if (m_world != scene.world || m_epoch != scene.epoch || m_states.buffer == VK_NULL_HANDLE) {
        drop_flights(); // they read what is replaced now
        if (!load_looks(gpu, scene, frame)) {
            return;
        }
        m_world = scene.world;
        m_epoch = scene.epoch;
        everything = true;
    }
    if (everything) {
        clear(frame);
        for (const world::ChunkHandle h : w.sorted_chunks()) {
            m_waiting.try_emplace(voxel::brick_key(w.resolve(h)->coord()));
        }
        m_changed.clear();
        for (const auto& [key, wait] : m_waiting) {
            m_changed.push_back({key, world::VoxelWorld::kAllNear, world::VoxelWorld::kAllNear});
        }
    }
    update_roofs(scene, pool);
    if (everything) {
        m_changed.clear();
    }
    for (const auto& [key, near, reached] : m_changed) {
        const IVec3 c = voxel::brick_from_key(key);
        const bool loaded = w.find_chunk(c).valid();
        const auto known = m_chunks.find(key);
        // A chunk that was already on screen: an edit, to be seen in the next picture.
        const bool edit = loaded && known != m_chunks.end();
        if (!loaded && known != m_chunks.end()) {
            free_range(&known->second.range, frame);
            free_range(&known->second.lid, frame);
            free_range(&known->second.models, frame);
            free_range(&known->second.light, frame);
            put_in_grid(c, nullptr);
            m_chunks.erase(known);
            ++m_revision;
        }
        if (!loaded) { // left behind: what is still there looks as it did
            m_waiting.erase(key);
            m_urgent.erase(key);
            m_lid_changed.insert(voxel::brick_key(c + IVec3{0, -1, 0}));
            continue;
        }
        for (i32 i = 0; i < 27; ++i) { // faces and AO look across the border
            const IVec3 n = c + IVec3{i % 3 - 1, i / 9 - 1, i / 3 % 3 - 1};
            const u64 k = voxel::brick_key(n);
            if (w.find_chunk(n).valid() && (i == 13 || m_chunks.contains(k) || m_waiting.contains(k))) {
                if ((near >> i & 1) != 0) {
                    if (edit) {
                        m_urgent.insert(k);
                    } else {
                        m_waiting[k] = {t0, false, false};
                    }
                }
                if ((reached >> i & 1) != 0) {
                    (edit ? m_dark_urgent : m_dark).insert(k);
                }
            }
        }
        m_lid_changed.insert(key);
        m_lid_changed.insert(voxel::brick_key(c + IVec3{0, -1, 0}));
    }

    const u64 budget = std::clamp((t0 - m_last_update) / 6, kLeastBudgetNs, kMostBudgetNs);
    m_last_update = t0;
    if (all) {
        drop_flights();
    } else {
        land(gpu, scene.cut, pool, frame);
    }
    take_ready(w, eye, t0, all);
    const bool background = scene.background && !all && pool.thread_count() > 2;
    const usize batch = all ? usize{256} : usize{pool.thread_count()};
    for (usize next = 0;;) {
        m_order.clear();
        take_nearest(m_urgent, eye, kChunksPerFrame);
        while (!background && m_order.size() < batch && next < m_ready.size()) {
            m_order.push_back(m_ready[next++]);
        }
        if (m_order.empty()) {
            break;
        }
        m_jobs.clear();
        for (const u64 key : m_order) {
            if (m_urgent.erase(key) + m_waiting.erase(key) == 0) {
                continue; // in both sets: already taken
            }
            Job j{voxel::brick_from_key(key), key, {}, {}};
            if (!w.find_chunk(j.chunk).valid()) {
                continue;
            }
            for (i32 i = 0; i < 27; ++i) {
                j.around[i] = blocks_of(w, j.chunk + IVec3{i % 3 - 1, i / 9 - 1, i / 3 % 3 - 1});
            }
            if (const auto it = m_mesh_flights.find(key); it != m_mesh_flights.end()) {
                it->second->stale = true;
            }
            m_jobs.push_back(j);
        }
        mesh_batch(gpu, scene, pool, frame);
        if (!all && (!m_urgent.empty() || platform::now_ns() - t0 > budget)) {
            break;
        }
    }
    if (background) {
        start_meshes(w, pool, t0 + budget);
    }
    update_lids(gpu, scene, pool, frame);
    // What the meshes have left of the time; every other frame gets some light in any case.
    const u64 spent = platform::now_ns() - t0;
    if (all || background || !m_dark_urgent.empty() || spent < budget || frame % 2 == 0) {
        update_light(gpu, scene, eye, all, pool, frame, budget - std::min(spent, budget));
    }

    m_stats.memory_bytes = m_stats.memory_used_bytes = 0;
    for (auto& p : m_pages) {
        if (p->dirty_hi > p->dirty_lo) {
            p->buffer.flush(gpu, usize{p->dirty_lo} * 4, usize{p->dirty_hi - p->dirty_lo} * 4);
        }
        p->dirty_lo = ~0u;
        p->dirty_hi = 0;
        m_stats.memory_bytes += usize{kPageWords} * 4;
        m_stats.memory_used_bytes += usize{p->alloc.used()} * 4;
    }
    m_stats.pending = static_cast<u32>(m_urgent.size() + m_waiting.size() + m_mesh_flights.size());
    m_stats.mesh_ms = static_cast<f64>(platform::now_ns() - t0) / 1e6;
}

void WorldMeshes::mesh_batch(const Gpu& gpu, const WorldScene& /*scene*/, jobs::Pool& pool, u64 frame) {
    const u32 count = static_cast<u32>(m_jobs.size());
    if (count == 0) {
        return;
    }
    const u32 parts = std::min(count, pool.thread_count() * 2);
    const u32 grain = (count + parts - 1) / parts;
    while (m_results.size() < count) {
        m_results.push_back(std::make_unique<mesh::BrickMesh>());
    }
    while (m_scratch.size() < (count + grain - 1) / grain) {
        m_scratch.push_back(std::make_unique<mesh::Scratch>());
    }
    if (m_details.size() < count) {
        m_details.resize(count);
        m_plants.resize(count);
        m_fluid_quads.resize(count);
    }
    struct Ctx {
        WorldMeshes* self;
        u32 grain;
    } ctx{this, grain};
    pool.parallel_for(
        count, grain,
        [](u32 begin, u32 end, void* user) {
            const Ctx& c = *static_cast<const Ctx*>(user);
            mesh::Scratch* s = c.self->m_scratch[begin / c.grain].get();
            for (u32 i = begin; i < end; ++i) {
                c.self->mesh_chunk(c.self->m_jobs[i], s, c.self->m_results[i].get(), &c.self->m_details[i],
                                   &c.self->m_plants[i], &c.self->m_fluid_quads[i]);
            }
        },
        &ctx);
    for (u32 i = 0; i < count; ++i) {
        take_mesh(gpu, m_jobs[i], *m_results[i], m_details[i], m_plants[i].size(), m_fluid_quads[i], frame);
    }
}

void WorldMeshes::mesh_chunk(Job& job, mesh::Scratch* s, mesh::BrickMesh* out,
                             std::vector<mesh::Quad>* details, std::vector<mesh::Quad>* plants,
                             std::vector<mesh::Quad>* fluids) const {
    std::memset(job.open, 0x3F, sizeof(Job::open));
    std::memset(job.face_count, 0, sizeof(Job::face_count));
    details->clear();
    plants->clear();
    fluids->clear();
    std::memset(job.model_start, 0, sizeof(Job::model_start));
    if (!job.around[13]) { // only air
        out->quads.clear();
        return;
    }
    mesh::gather(job.around, s);
    if (m_has_fluids) {
        mesh_fluids(s->voxels, m_fluids, m_glass.data(), fluids);
    }
    if (m_blocks->has_models()) {
        std::vector<mesh::Quad>* sides = s->sides;
        take_models(s->voxels, *m_blocks, m_model.data(), m_glass.data(), m_plant.data(), sides, plants);
        for (u32 f = 0; f < 7; ++f) {
            job.model_start[f] = static_cast<u32>(details->size());
            details->insert(details->end(), sides[f].begin(), sides[f].end());
            sides[f].clear();
        }
        job.model_start[7] = static_cast<u32>(details->size());
        details->insert(details->end(), plants->begin(), plants->end());
    }
    mesh::mesh_brick(s, out, m_glass.data());
    sort_faces(out, &s->quads, &job);
    mesh::find_passages(*s, job.open);
}

// Solid ones first, each kind still by faces.
void WorldMeshes::sort_faces(mesh::BrickMesh* m, std::vector<mesh::Quad>* sorted, Job* job) const {
    sorted->clear();
    for (u32 kind = 0; kind < 3; ++kind) {
        for (u32 f = 0; f < 6; ++f) {
            const usize start = sorted->size();
            for (u32 i = m->face_start[f]; i < m->face_start[f] + m->face_count[f]; ++i) {
                const mesh::Quad q = m->quads[i];
                const u16 v = static_cast<u16>(q.b);
                const u32 is = !is_glass(m_glass.data(), v) ? 0 : is_glass(m_thin.data(), v) ? 2 : 1;
                if (is == kind) {
                    sorted->push_back(q);
                }
            }
            job->face_start[kind][f] = static_cast<u32>(start);
            job->face_count[kind][f] = static_cast<u32>(sorted->size() - start);
        }
    }
    std::copy(sorted->begin(), sorted->end(), m->quads.begin());
}

void WorldMeshes::take_mesh(const Gpu& gpu, const Job& job, const mesh::BrickMesh& r,
                            const std::vector<mesh::Quad>& details, usize plants,
                            const std::vector<mesh::Quad>& fluids, u64 frame) {
    ++m_stats.meshed;
    ++m_revision;
    const auto [it, fresh] = m_chunks.try_emplace(job.key);
    Entry& e = it->second;
    e.chunk = job.chunk;
    if (fresh) {
        put_in_grid(e.chunk, &e);
    }
    std::memcpy(e.open, job.open, sizeof(e.open));
    if (!e.lit) {
        m_dark.insert(job.key);
    }
    free_range(&e.models, frame);
    e.model_quads = e.plant_quads = 0;
    if (!details.empty() && store(gpu, nullptr, 0, details, &e.models)) {
        e.model_quads = static_cast<u32>(details.size());
        std::memcpy(e.model_start, job.model_start, sizeof(e.model_start));
        e.plant_quads = static_cast<u32>(plants);
    }
    free_range(&e.fluid, frame);
    e.fluid_quads = 0;
    if (!fluids.empty() && store(gpu, nullptr, 0, fluids, &e.fluid)) {
        e.fluid_quads = static_cast<u32>(fluids.size());
    }
    free_range(&e.range, frame);
    if (r.empty() || !store(gpu, r.occupancy, mesh::kOccupancyWords, r.quads, &e.range)) {
        return;
    }
    std::memcpy(e.face_start, job.face_start, sizeof(e.face_start));
    std::memcpy(e.face_count, job.face_count, sizeof(e.face_count));
}

void WorldMeshes::take_light(const Gpu& gpu, const LightJob& job, u64 frame) {
    Entry& e = m_chunks[job.key];
    free_range(&e.light, frame);
    e.light_value = job.words.empty() ? job.value : u16{15};
    e.lit = true;
    if (!job.words.empty()) {
        (void)store(gpu, job.words.data(), static_cast<u32>(job.words.size()), {}, &e.light);
    }
    ++m_stats.lit;
}

void WorldMeshes::drop_flights() {
    for (auto& [key, f] : m_mesh_flights) {
        m_flight_pool->wait(f->handle);
    }
    for (auto& [key, f] : m_light_flights) {
        m_flight_pool->wait(f->handle);
    }
    // Not lost: a chunk that has no mesh or light yet is asked for again.
    for (auto& [key, f] : m_mesh_flights) {
        m_waiting.try_emplace(key);
    }
    for (auto& [key, f] : m_light_flights) {
        m_dark.insert(key);
    }
    m_mesh_flights.clear();
    m_light_flights.clear();
}

void WorldMeshes::land(const Gpu& gpu, bool cut, jobs::Pool& pool, u64 frame) {
    const auto take = [&](auto& flights, auto& free, auto&& use) {
        for (auto it = flights.begin(); it != flights.end();) {
            auto& f = it->second;
            if (!pool.done(f->handle)) {
                ++it;
                continue;
            }
            if (!f->stale && m_world->find_chunk(f->job.chunk).valid()) {
                use(*f);
            }
            std::fill(std::begin(f->held), std::end(f->held), nullptr);
            free.push_back(std::move(f));
            it = flights.erase(it);
        }
    };
    take(m_mesh_flights, m_free_meshes, [&](const MeshFlight& f) {
        take_mesh(gpu, f.job, f.mesh, f.details, f.plants.size(), f.fluids, frame);
        if (cut) {
            m_lid_changed.insert(f.job.key);
        }
    });
    take(m_light_flights, m_free_lights, [&](const LightFlight& f) {
        if (m_chunks.contains(f.job.key)) {
            take_light(gpu, f.job, frame);
        }
    });
}

void WorldMeshes::start_meshes(const world::VoxelWorld& w, jobs::Pool& pool, u64 until) {
    m_flight_pool = &pool;
    const usize most = usize{pool.thread_count()} * 2;
    for (const u64 key : m_ready) {
        if (m_mesh_flights.size() >= most || (!m_mesh_flights.empty() && platform::now_ns() > until)) {
            break;
        }
        // One that is still under way with older voxels comes first.
        if (m_mesh_flights.contains(key) || m_waiting.erase(key) == 0) {
            continue;
        }
        const IVec3 c = voxel::brick_from_key(key);
        if (!w.find_chunk(c).valid()) {
            continue;
        }
        std::unique_ptr<MeshFlight> f;
        if (m_free_meshes.empty()) {
            f = std::make_unique<MeshFlight>();
        } else {
            f = std::move(m_free_meshes.back());
            m_free_meshes.pop_back();
        }
        f->self = this;
        f->stale = false;
        f->job.chunk = c;
        f->job.key = key;
        hold(w, c, f->held, f->job.around);
        MeshFlight* p = m_mesh_flights.emplace(key, std::move(f)).first->second.get();
        p->handle = pool.spawn(
            VF_PRIORITY_NORMAL,
            [](void* user) {
                MeshFlight& m = *static_cast<MeshFlight*>(user);
                m.self->mesh_chunk(m.job, &m.scratch, &m.mesh, &m.details, &m.plants, &m.fluids);
            },
            p);
    }
}

void WorldMeshes::start_lights(const world::VoxelWorld& w, const std::vector<u64>& order, jobs::Pool& pool,
                               usize most, u64 until) {
    m_flight_pool = &pool;
    u32 started = 0; // two in any case: the meshes may have taken all the time of the frame
    for (const u64 key : order) {
        if (m_light_flights.size() >= most || (started >= 2 && platform::now_ns() > until)) {
            break;
        }
        if (m_light_flights.contains(key) || m_dark.erase(key) == 0) {
            continue;
        }
        ++started;
        std::unique_ptr<LightFlight> f;
        if (m_free_lights.empty()) {
            f = std::make_unique<LightFlight>();
        } else {
            f = std::move(m_free_lights.back());
            m_free_lights.pop_back();
        }
        f->self = this;
        f->stale = false;
        f->job.chunk = voxel::brick_from_key(key);
        f->job.key = key;
        hold(w, f->job.chunk, f->held, f->job.around);
        roof_over(f->job.chunk, f->work.roof); // the roofs change on the main thread
        LightFlight* p = m_light_flights.emplace(key, std::move(f)).first->second.get();
        p->handle = pool.spawn(
            VF_PRIORITY_NORMAL,
            [](void* user) {
                LightFlight& l = *static_cast<LightFlight*>(user);
                l.self->light_chunk(l.job, l.work);
            },
            p);
    }
}

void WorldMeshes::update_lids(const Gpu& gpu, const WorldScene& scene, jobs::Pool& pool, u64 frame) {
    const bool moved = scene.cut != m_cut || (scene.cut && scene.cut_y != m_cut_y);
    m_cut = scene.cut;
    m_cut_y = scene.cut_y;
    m_lids.clear();
    const i32 layer = scene.cut_y - 1, chunk_y = layer >> voxel::kBrickShift;
    const auto add = [&](u64 key, Entry& e) {
        free_range(&e.lid, frame);
        e.lid_quads = 0;
        if (scene.cut && e.chunk.y == chunk_y) {
            m_lids.push_back({key,
                              blocks_of(*scene.world, e.chunk),
                              blocks_of(*scene.world, e.chunk + IVec3{0, (layer & 31) == 31 ? 1 : 0, 0}),
                              {}});
        }
    };
    if (moved) {
        for (auto& [key, e] : m_chunks) {
            add(key, e);
        }
        m_lid_changed.clear();
    } else if (scene.cut) {
        for (const Job& j : m_jobs) { // the last batch: chunks seen for the first time
            m_lid_changed.insert(j.key);
        }
        for (const u64 key : m_lid_changed) {
            if (const auto it = m_chunks.find(key); it != m_chunks.end()) {
                add(key, it->second);
            }
        }
        m_lid_changed.clear();
    } else {
        m_lid_changed.clear();
    }
    struct Ctx {
        WorldMeshes* self;
        u32 y;
    } ctx{this, static_cast<u32>(layer & 31)};
    pool.parallel_for(
        static_cast<u32>(m_lids.size()), 8,
        [](u32 begin, u32 end, void* user) {
            const Ctx& c = *static_cast<const Ctx*>(user);
            u16 at[1024], above[1024];
            for (u32 i = begin; i < end; ++i) {
                LidJob& j = c.self->m_lids[i];
                if (!j.brick || !j.above) {
                    continue; // air, or nothing above: no hidden faces
                }
                for (u32 k = 0; k < 1024; ++k) {
                    at[k] = j.brick->get(voxel::local_index(k & 31, c.y, k >> 5));
                    above[k] = j.above->get(voxel::local_index(k & 31, (c.y + 1) & 31, k >> 5));
                    for (u16* v : {&at[k], &above[k]}) { // block models have no lids
                        *v = is_glass(c.self->m_model.data(), *v) ? u16{0} : *v;
                    }
                }
                mesh_lid(at, above, c.y, c.self->m_glass.data(), &j.quads);
            }
        },
        &ctx);
    for (const LidJob& j : m_lids) {
        Entry& e = m_chunks[j.key];
        if (!j.quads.empty() && store(gpu, nullptr, 0, j.quads, &e.lid)) {
            e.lid_quads = static_cast<u32>(j.quads.size());
        }
    }
}

// Waiting chunks that may be meshed now, nearest first.
void WorldMeshes::take_ready(const world::VoxelWorld& w, IVec3 eye, u64 now, bool all) {
    m_ready.clear();
    for (auto& [key, wait] : m_waiting) {
        if (!all && !wait.counted) {
            wait.counted = wait.complete = true;
            const IVec3 c = voxel::brick_from_key(key);
            for (i32 i = 0; i < 27 && wait.complete; ++i) {
                wait.complete = w.find_chunk(c + IVec3{i % 3 - 1, i / 9 - 1, i / 3 % 3 - 1}).valid();
            }
        }
        if (all || wait.complete || now - wait.since > kPatienceNs) {
            m_ready.push_back(key);
        }
    }
    const auto far = [&](u64 k) {
        const IVec3 d = voxel::brick_from_key(k) - eye;
        return i64{d.x} * d.x + i64{d.y} * d.y + i64{d.z} * d.z;
    };
    const auto nearer = [&](u64 a, u64 b) {
        const i64 x = far(a), y = far(b);
        return x != y ? x < y : a < b;
    };
    constexpr usize kMost = 512; // more never fit into a frame
    if (!all && m_ready.size() > kMost) {
        std::nth_element(m_ready.begin(), m_ready.begin() + kMost, m_ready.end(), nearer);
        m_ready.resize(kMost);
    }
    std::sort(m_ready.begin(), m_ready.end(), nearer);
}

void WorldMeshes::build_grid() {
    // Numbers for people: while the world comes in, not in every frame.
    if (m_counted_revision != m_revision && (m_waiting.empty() || m_frame % 64 == 0)) {
        m_counted_revision = m_revision;
        m_stats.chunks = m_stats.models = 0;
        m_stats.quads = 0;
        for (const auto& [key, e] : m_chunks) {
            m_stats.chunks += e.drawn() ? 1 : 0;
            for (u32 i = 0; i < 18 && e.range.words != 0; ++i) {
                m_stats.quads += e.face_count[i / 6][i % 6];
            }
            m_stats.quads += e.model_quads;
            m_stats.models += e.model_quads;
        }
    }
    if (!m_grid_old) {
        return;
    }
    m_grid_old = false;
    IVec3 lo{INT32_MAX, INT32_MAX, INT32_MAX}, hi{INT32_MIN, INT32_MIN, INT32_MIN};
    for (const auto& [key, e] : m_chunks) {
        const IVec3 c = voxel::brick_from_key(key);
        lo = {std::min(lo.x, c.x), std::min(lo.y, c.y), std::min(lo.z, c.z)};
        hi = {std::max(hi.x, c.x), std::max(hi.y, c.y), std::max(hi.z, c.z)};
    }
    m_grid.clear();
    m_grid_size = {};
    if (m_chunks.empty()) {
        return;
    }
    constexpr i32 kRoom = 4; // for the chunks of the next seconds of a flight
    lo = lo - IVec3{kRoom, 1, kRoom};
    hi = hi + IVec3{kRoom, 1, kRoom};
    const i64 x = i64{hi.x} - lo.x + 1, y = i64{hi.y} - lo.y + 1, z = i64{hi.z} - lo.z + 1;
    if (x > kMaxGrid || y > kMaxGrid || z > kMaxGrid || x * y > kMaxGrid || x * y * z > kMaxGrid) {
        return; // places far apart: walked without
    }
    m_grid_low = lo;
    m_grid_size = {static_cast<i32>(x), static_cast<i32>(y), static_cast<i32>(z)};
    m_grid.assign(static_cast<usize>(x * y * z), nullptr);
    for (auto& [key, e] : m_chunks) {
        put_in_grid(voxel::brick_from_key(key), &e);
    }
}

void WorldMeshes::put_in_grid(IVec3 chunk, Entry* e) {
    const IVec3 c = chunk - m_grid_low;
    if (c.x < 0 || c.y < 0 || c.z < 0 || c.x >= m_grid_size.x || c.y >= m_grid_size.y ||
        c.z >= m_grid_size.z) {
        m_grid_old = m_grid_old || e != nullptr;
        return;
    }
    m_grid[static_cast<usize>(c.x + m_grid_size.x * (c.z + m_grid_size.z * c.y))] = e;
}

// What the eye can reach through open voxels, never turning back: a straight line does not either. So
// caves without a way to them and valleys behind closed ground are not drawn. Every step leads away from
// the eye, a chunk is entered from all sides before it is left.
void WorldMeshes::walk(const Vec4 (&planes)[5], IVec3 eye, IVec3 anchor) {
    m_seen.clear();
    m_sees_beyond = false;
    const IVec3 size = m_grid_size;
    const auto index = [&](IVec3 c) { return static_cast<u32>(c.x + size.x * (c.z + size.z * c.y)); };
    const auto in_view = [&](IVec3 c) {
        const IVec3 o =
            IVec3{(c.x + m_grid_low.x) * kSize, (c.y + m_grid_low.y) * kSize, (c.z + m_grid_low.z) * kSize} -
            anchor;
        const Vec3 lo{static_cast<f32>(o.x), static_cast<f32>(o.y), static_cast<f32>(o.z)};
        return std::none_of(std::begin(planes), std::end(planes), [&](const Vec4& p) {
            return p.x * (lo.x + (p.x > 0 ? static_cast<f32>(kSize) : 0)) +
                       p.y * (lo.y + (p.y > 0 ? static_cast<f32>(kSize) : 0)) +
                       p.z * (lo.z + (p.z > 0 ? static_cast<f32>(kSize) : 0)) + p.w <
                   0;
        });
    };
    m_entered.assign(m_grid.size(), 0);
    m_walk.clear();
    const IVec3 from = eye - m_grid_low;
    m_walk.push_back(index(from));
    m_entered[index(from)] = 0x40; // the eye is inside: every side is open
    for (usize i = 0; i < m_walk.size(); ++i) {
        const u32 at = m_walk[i];
        const i32 row = static_cast<i32>(at) / size.x;
        const IVec3 c{static_cast<i32>(at) % size.x, row / size.z, row % size.z};
        Entry* e = m_grid[at];
        u32 out = 0x3F;
        if (!e) {
            m_sees_beyond = true; // not there yet
        } else {
            e->seen = m_frame;
            if (e->drawn()) {
                m_seen.push_back(e);
            }
            if (m_entered[at] != 0x40) {
                out = 0;
                for (u32 f = 0; f < 6; ++f) {
                    out |= (m_entered[at] >> f & 1) != 0 ? e->open[f] : 0u;
                }
            }
        }
        const i32 side[3] = {c.x - from.x, c.y - from.y, c.z - from.z};
        for (u32 f = 0; f < 6; ++f) {
            const i32 step = (f & 1) == 0 ? 1 : -1;
            if ((out >> f & 1) == 0 || side[f >> 1] * step < 0) {
                continue;
            }
            const IVec3 n = c + IVec3{f >> 1 == 0 ? step : 0, f >> 1 == 1 ? step : 0, f >> 1 == 2 ? step : 0};
            if (n.x < 0 || n.y < 0 || n.z < 0 || n.x >= size.x || n.y >= size.y || n.z >= size.z) {
                m_sees_beyond = true;
                continue;
            }
            const u32 to = index(n);
            if (m_entered[to] == 0) {
                if (!in_view(n)) {
                    continue;
                }
                m_walk.push_back(to);
            }
            m_entered[to] |= static_cast<u8>(1u << (f ^ 1));
        }
    }
}

void WorldMeshes::take_nearest(const std::unordered_set<u64>& from, IVec3 eye, usize limit) {
    const usize first = m_order.size();
    if (first >= limit) {
        return;
    }
    m_order.insert(m_order.end(), from.begin(), from.end());
    const auto begin = m_order.begin() + static_cast<std::ptrdiff_t>(first);
    const usize want = std::min(limit - first, from.size());
    const auto far = [&](u64 k) {
        const IVec3 d = voxel::brick_from_key(k) - eye;
        return i64{d.x} * d.x + i64{d.y} * d.y + i64{d.z} * d.z;
    };
    const auto nearer = [&](u64 a, u64 b) {
        const i64 x = far(a), y = far(b);
        return x != y ? x < y : a < b;
    };
    if (want < from.size()) {
        std::nth_element(begin, begin + static_cast<std::ptrdiff_t>(want), m_order.end(), nearer);
        m_order.resize(first + want);
    }
}

// The roofs of the changed chunks; where one changed, everything below may be darker or brighter.
void WorldMeshes::update_roofs(const WorldScene& scene, jobs::Pool& pool) {
    if (m_changed.empty()) {
        return;
    }
    struct Work {
        const voxel::Brick* brick = nullptr;
        std::unique_ptr<Roof> roof;
    };
    std::vector<Work> work(m_changed.size());
    for (usize i = 0; i < work.size(); ++i) {
        work[i].brick = blocks_of(*scene.world, voxel::brick_from_key(m_changed[i].key));
    }
    struct Ctx {
        const world::LightTraits* traits;
        Work* work;
    } ctx{m_traits.data(), work.data()};
    pool.parallel_for(
        static_cast<u32>(work.size()), 4,
        [](u32 begin, u32 end, void* user) {
            const Ctx& c = *static_cast<const Ctx*>(user);
            u16 row[32];
            for (u32 i = begin; i < end; ++i) {
                const voxel::Brick* b = c.work[i].brick;
                if (!b || b->empty()) {
                    continue;
                }
                auto roof = std::make_unique<Roof>();
                bool any = false;
                for (u32 z = 0; z < 32; ++z) {
                    u32 open = ~0u; // columns without a roof yet
                    std::memset(roof->top + z * 32, 0, 32);
                    for (u32 y = 32; y-- > 0 && open != 0;) {
                        b->read_row(voxel::local_index(0, y, z), 32, row);
                        for (u32 m = open; m != 0; m &= m - 1) {
                            const u32 x = static_cast<u32>(std::countr_zero(m));
                            if (row[x] != 0 && c.traits[row[x]].holds) {
                                roof->top[z * 32 + x] = static_cast<u8>(y + 1);
                                open &= ~(1u << x);
                                any = true;
                            }
                        }
                    }
                }
                if (any) {
                    c.work[i].roof = std::move(roof);
                }
            }
        },
        &ctx);
    for (usize i = 0; i < work.size(); ++i) {
        const u64 key = m_changed[i].key;
        const IVec3 c = voxel::brick_from_key(key);
        m_top_y = std::max(m_top_y, c.y);
        m_bottom_y = std::min(m_bottom_y, c.y);
        const auto old = m_roofs.find(key);
        const Roof* before = old == m_roofs.end() ? nullptr : old->second.get();
        const Roof* now = work[i].roof.get();
        const bool same =
            (!before && !now) || (before && now && std::memcmp(before->top, now->top, 1024) == 0);
        if (same) {
            continue;
        }
        if (!scene.world->find_chunk(c).valid()) { // left behind, no hole in the roof
            m_roofs.erase(old);
            continue;
        }
        // Below, only where the sky of a changed column was open or is now, and within reach of it.
        i32 lowest = 32, x0 = 32, x1 = -1, z0 = 32, z1 = -1;
        for (i32 q = 0; q < 1024; ++q) {
            const i32 was = before ? before->top[q] : 0, is = now ? now->top[q] : 0;
            if (was != is) {
                lowest = std::min({lowest, was, is});
                x0 = std::min(x0, q & 31), x1 = std::max(x1, q & 31);
                z0 = std::min(z0, q >> 5), z1 = std::max(z1, q >> 5);
            }
        }
        const bool edit = m_chunks.contains(key);
        const i32 bottom = lowest == 0 ? m_bottom_y : c.y - 1; // a roof is left here: dark below
        for (i32 y = c.y - 1; y >= bottom; --y) {
            for (i32 k = 0; k < 9; ++k) {
                const i32 dx = k % 3 - 1, dz = k / 3 - 1;
                if ((dx < 0 && x0 >= 16) || (dx > 0 && x1 <= 15) || (dz < 0 && z0 >= 16) ||
                    (dz > 0 && z1 <= 15)) {
                    continue;
                }
                const u64 below = voxel::brick_key({c.x + k % 3 - 1, y, c.z + k / 3 - 1});
                if (m_chunks.contains(below)) {
                    (edit ? m_dark_urgent : m_dark).insert(below);
                }
            }
        }
        if (now) {
            m_roofs[key] = std::move(work[i].roof);
        } else {
            m_roofs.erase(old);
        }
    }
}

// The lowest open height of the 64 x 64 columns around a chunk (world/light.h).
void WorldMeshes::roof_over(IVec3 chunk, i32* roof) const {
    for (i32 k = 0; k < 9; ++k) {
        const i32 dx = k % 3 - 1, dz = k / 3 - 1;
        const i32 x0 = std::max(dx * 32 + 16, 0), x1 = std::min(dx * 32 + 48, 64);
        const i32 z0 = std::max(dz * 32 + 16, 0), z1 = std::min(dz * 32 + 48, 64);
        for (i32 z = z0; z < z1; ++z) {
            std::fill(&roof[z * 64 + x0], &roof[z * 64 + x0] + (x1 - x0), -16);
        }
        for (i32 y = chunk.y - 1; y <= m_top_y; ++y) { // the highest one wins
            const auto it = m_roofs.find(voxel::brick_key({chunk.x + dx, y, chunk.z + dz}));
            if (it == m_roofs.end()) {
                continue;
            }
            const i32 base = (y - chunk.y) * 32;
            for (i32 z = z0; z < z1; ++z) {
                const u8* top = it->second->top + (z - dz * 32 - 16) * 32;
                for (i32 x = x0; x < x1; ++x) {
                    const u8 t = top[x - dx * 32 - 16];
                    roof[z * 64 + x] = t != 0 ? base + t : roof[z * 64 + x];
                }
            }
        }
    }
}

void WorldMeshes::light_chunk(LightJob& job, LightWork& work) const {
    job.words.clear();
    if (world::compute_light(job.around, work.roof, m_traits, &work.scratch, work.out)) {
        job.value = work.out[0];
        return;
    }
    // Blocks of 4³ values; most are uniform.
    job.words.resize(729);
    for (u32 b = 0; b < 729; ++b) {
        const u32 x = b % 9 * 4, z = b / 9 % 9 * 4, y = b / 81 * 4;
        u16 v[64];
        for (u32 i = 0; i < 64; ++i) {
            v[i] = work.out[(x + (i & 3)) + 36 * ((z + (i >> 2 & 3)) + 36 * (y + (i >> 4)))];
        }
        if (std::all_of(v + 1, v + 64, [&](u16 q) { return q == v[0]; })) {
            job.words[b] = 1u << 31 | v[0];
            continue;
        }
        job.words[b] = static_cast<u32>(job.words.size());
        for (u32 i = 0; i < 64; i += 2) {
            job.words.push_back(u32{v[i]} | u32{v[i + 1]} << 16);
        }
    }
}

void WorldMeshes::update_light(const Gpu& gpu, const WorldScene& scene, IVec3 eye, bool all, jobs::Pool& pool,
                               u64 frame, u64 budget) {
    const u64 t0 = platform::now_ns();
    const world::VoxelWorld& w = *scene.world;
    // Chunks without faces are not lit. First come those that the eye reaches or that lie around it: most of
    // the others are caves that nobody sees, they wait until there is nothing else to do.
    std::erase_if(m_dark_urgent, [&](u64 key) {
        const auto it = m_chunks.find(key);
        return it == m_chunks.end() || !it->second.drawn();
    });
    const auto far = [&](u64 k) {
        const IVec3 d = voxel::brick_from_key(k) - eye;
        return i64{d.x} * d.x + i64{d.y} * d.y + i64{d.z} * d.z;
    };
    const auto nearer = [&](u64 a, u64 b) {
        const i64 x = far(a), y = far(b);
        return x != y ? x < y : a < b;
    };
    // There may be thousands: looked through now and then, the list lasts for the frames between.
    const bool background = scene.background && !all && pool.thread_count() > 2;
    if (!background || frame % 8 == 0) {
        m_wanted.clear();
        m_unseen.clear();
        std::erase_if(m_dark, [&](u64 key) {
            const auto it = m_chunks.find(key);
            if (it == m_chunks.end() || !it->second.drawn()) {
                return true;
            }
            const bool wanted = all || it->second.seen + 2 >= frame || far(key) <= 9;
            (wanted ? m_wanted : m_unseen).push_back(key);
            return false;
        });
        for (std::vector<u64>* list : {&m_wanted, &m_unseen}) {
            const usize most = usize{kLightPerFrame} * 4;
            if (!all && list->size() > most) {
                std::nth_element(list->begin(), list->begin() + most, list->end(), nearer);
                list->resize(most);
            }
            std::sort(list->begin(), list->end(), nearer);
        }
    }
    if (background) {
        start_lights(w, m_wanted, pool, pool.thread_count(), t0 + budget);
        if (m_waiting.empty()) { // nothing else to do
            start_lights(w, m_unseen, pool, 2, t0 + budget);
        }
    }
    const bool idle = m_wanted.empty() && m_dark_urgent.empty() && m_waiting.empty();
    const std::vector<u64>& turn = idle ? m_unseen : m_wanted;
    usize next = 0;
    do {
        m_order.clear();
        // One chunk per thread at a time: edits first and all of them, the rest while there is time.
        const usize batch = all ? usize{kLightPerFrame} * 4 : std::max<usize>(2, pool.thread_count() / 2);
        take_nearest(m_dark_urgent, eye, batch);
        while (!background && m_order.size() < batch && next < turn.size()) {
            m_order.push_back(turn[next++]);
        }
        m_light_jobs.resize(std::max(m_light_jobs.size(), m_order.size()));
        u32 count = 0;
        for (const u64 key : m_order) {
            if (m_dark_urgent.erase(key) + m_dark.erase(key) == 0) {
                continue;
            }
            if (const auto it = m_light_flights.find(key); it != m_light_flights.end()) {
                it->second->stale = true;
            }
            LightJob& j = m_light_jobs[count++];
            j.key = key;
            j.chunk = voxel::brick_from_key(key);
            for (i32 i = 0; i < 27; ++i) {
                j.around[i] = blocks_of(w, j.chunk + IVec3{i % 3 - 1, i / 9 - 1, i / 3 % 3 - 1});
            }
        }
        if (count == 0) {
            break;
        }
        const u32 parts = std::min(count, pool.thread_count() * 2), grain = (count + parts - 1) / parts;
        while (m_light_work.size() < (count + grain - 1) / grain) {
            m_light_work.push_back(std::make_unique<LightWork>());
        }
        struct Ctx {
            WorldMeshes* self;
            u32 grain;
        } ctx{this, grain};
        pool.parallel_for(
            count, grain,
            [](u32 begin, u32 end, void* user) {
                const Ctx& c = *static_cast<const Ctx*>(user);
                for (u32 i = begin; i < end; ++i) {
                    LightWork& work = *c.self->m_light_work[begin / c.grain];
                    c.self->roof_over(c.self->m_light_jobs[i].chunk, work.roof);
                    c.self->light_chunk(c.self->m_light_jobs[i], work);
                }
            },
            &ctx);
        for (u32 i = 0; i < count; ++i) {
            take_light(gpu, m_light_jobs[i], frame);
        }
    } while (all || (m_stats.lit < kLightPerFrame &&
                     (!m_dark_urgent.empty() || (!idle && platform::now_ns() - t0 < budget))));
    m_stats.light_ms = static_cast<f64>(platform::now_ns() - t0) / 1e6;
    m_stats.dark = static_cast<u32>(m_dark_urgent.size() + m_dark.size() + m_light_flights.size());
}

void WorldMeshes::light_of(IVec3 chunk, u64* address, u32* value) const {
    const auto it = m_chunks.find(voxel::brick_key(chunk));
    *address = 0;
    *value = 15; // the open sky
    if (it != m_chunks.end()) {
        const Entry& e = it->second;
        *value = e.light_value;
        *address = e.light.words == 0 ? 0 : m_pages[e.light.page]->buffer.address + u64{e.light.base} * 4;
    }
}

u32 WorldMeshes::cull(const Gpu& gpu, u32 slot, const WorldScene& scene, const Mat4& vp, Vec3 eye, bool ortho,
                      Vec3 forward, IVec3 anchor, Occlusion& occlusion) {
    const u64 t0 = platform::now_ns();
    Slot& s = m_slots[slot];
    const usize items = m_chunks.size() * 5 + 1, commands = m_chunks.size() * 32 + 1;
    std::string error;
    if (s.items.size < items * sizeof(Item)) { // the slot's previous frame is done
        s.items.destroy(gpu);
        if (!s.items.create(gpu, items * 2 * sizeof(Item), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &error)) {
            VF_ERROR("render", "draw list of the world: {}", error);
            return 0;
        }
    }
    if (s.commands.size < commands * sizeof(VkDrawIndexedIndirectCommand)) {
        s.commands.destroy(gpu);
        if (!s.commands.create(gpu, commands * 2 * sizeof(VkDrawIndexedIndirectCommand),
                               VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT, &error)) {
            VF_ERROR("render", "draw list of the world: {}", error);
            return 0;
        }
    }
    // Planes of the view: left, right, top, bottom, near.
    Vec4 planes[5];
    for (i32 i = 0; i < 5; ++i) {
        const i32 row = i < 4 ? i / 2 : 2;
        const f32 sign = i % 2 == 0 ? 1.0f : -1.0f;
        const f32 k = i < 4 ? sign : -1.0f; // near: z <= w (reversed)
        planes[i] = {vp.at(3, 0) + k * vp.at(row, 0), vp.at(3, 1) + k * vp.at(row, 1),
                     vp.at(3, 2) + k * vp.at(row, 2), vp.at(3, 3) + k * vp.at(row, 3)};
    }
    // Written here first: reading back mapped memory is slow.
    m_items.resize(items);
    m_commands.resize(commands);
    Item* item = m_items.data();
    VkDrawIndexedIndirectCommand* cmd = m_commands.data();
    u32 item_count = 0, cmd_count = 0;
    build_grid();
    m_stats.visible = 0;
    m_stats.quads_drawn = 0;
    constexpr f32 kEdge = static_cast<f32>(kSize);
    const auto chunk_of = [&](f32 v, i32 a) {
        return static_cast<i32>(std::floor(v / kEdge)) + (a >> voxel::kBrickShift);
    };
    const IVec3 at_chunk{chunk_of(eye.x, anchor.x), chunk_of(eye.y, anchor.y), chunk_of(eye.z, anchor.z)};
    const IVec3 in_grid = at_chunk - m_grid_low;
    if (!ortho && !scene.cut && in_grid.x >= 0 && in_grid.y >= 0 && in_grid.z >= 0 &&
        in_grid.x < m_grid_size.x && in_grid.y < m_grid_size.y && in_grid.z < m_grid_size.z) {
        walk(planes, at_chunk, anchor);
    } else {
        m_sees_beyond = true;
        m_seen.clear();
        for (auto& [key, e] : m_chunks) {
            e.seen = m_frame;
            if (e.drawn()) {
                m_seen.push_back(&e);
            }
        }
    }
    std::erase_if(m_seen, [&](const Entry* e) {
        const IVec3 o = IVec3{e->chunk.x * kSize, e->chunk.y * kSize, e->chunk.z * kSize} - anchor;
        const Vec3 lo{static_cast<f32>(o.x), static_cast<f32>(o.y), static_cast<f32>(o.z)};
        const Vec3 hi{lo.x + kEdge, lo.y + kEdge, lo.z + kEdge};
        const bool outside = std::any_of(std::begin(planes), std::end(planes), [&](const Vec4& p) {
            return p.x * (p.x > 0 ? hi.x : lo.x) + p.y * (p.y > 0 ? hi.y : lo.y) +
                       p.z * (p.z > 0 ? hi.z : lo.z) + p.w <
                   0;
        });
        return outside || occlusion.hidden(voxel::brick_key(e->chunk), lo, hi);
    });
    // Blocks first, nearest first: what stands behind them costs nothing. Then the models, which the card
    // cannot sort out as early.
    enum Pass : u32 { kSolid, kClear, kModels, kFluids };
    for (const Pass pass : {kSolid, kClear, kModels, kFluids}) {
        const bool models = pass == kModels;
        if (pass == kClear) {
            m_solid_draws = scene.cut ? 0 : cmd_count; // the cut throws pixels of all of them away
        }
        if (pass == kFluids) { // seen through: what lies behind goes first
            m_fluid_draws = cmd_count;
            std::reverse(m_seen.begin(), m_seen.end());
        }
        for (const Entry* entry : m_seen) {
            const Entry& e = *entry;
            if (pass == kFluids && e.fluid_quads == 0) {
                continue;
            }
            if (models && e.model_quads == 0) {
                continue;
            }
            const i32 bottom = e.chunk.y * kSize;
            if (scene.cut && bottom >= scene.cut_y) {
                continue;
            }
            const IVec3 o = IVec3{e.chunk.x * kSize, bottom, e.chunk.z * kSize} - anchor;
            const Vec3 lo{static_cast<f32>(o.x), static_cast<f32>(o.y), static_cast<f32>(o.z)};
            const bool outside = std::any_of(std::begin(planes), std::end(planes), [&](const Vec4& p) {
                return p.x * (lo.x + (p.x > 0 ? kEdge : 0)) + p.y * (lo.y + (p.y > 0 ? kEdge : 0)) +
                           p.z * (lo.z + (p.z > 0 ? kEdge : 0)) + p.w <
                       0;
            });
            if (outside) {
                continue;
            }
            // The strip where the far land takes over throws pixels away; behind it only the far land is
            // drawn.
            const Vec3 mid{lo.x + kEdge / 2 - eye.x, 0, lo.z + kEdge / 2 - eye.z};
            const f32 aside = std::hypot(mid.x, mid.z);
            const bool fades = scene.fade > 0 && aside + kEdge * 0.71f > scene.fade_end - scene.fade;
            if (fades && aside - kEdge * 0.71f > scene.fade_end) {
                continue;
            }
            m_stats.visible += pass == kSolid ? 1 : 0;
            const auto draw = [&](const Range& r, u32 kind, u32 first, u32 count) {
                const i32 begin = static_cast<i32>(first * 4);
                if (cmd_count > 0 && cmd[cmd_count - 1].firstInstance == item_count &&
                    cmd[cmd_count - 1].indexCount / 6 + count <= kMostQuads &&
                    cmd[cmd_count - 1].vertexOffset +
                            static_cast<i32>(cmd[cmd_count - 1].indexCount / 6 * 4) ==
                        begin) {
                    cmd[cmd_count - 1].indexCount += count * 6;
                } else {
                    const auto address = [&](const Range& x) {
                        return x.words == 0 ? u64{0} : m_pages[x.page]->buffer.address + u64{x.base} * 4;
                    };
                    Item it{{o.x, o.y, o.z}, kind, address(r), address(e.light), e.light_value, {}};
                    std::memcpy(&item[item_count], &it, sizeof(it));
                    cmd[cmd_count++] = {count * 6, 1, 0, begin, item_count};
                }
                m_stats.quads_drawn += count;
            };
            // Can a face that looks along f be seen from the front? `reach`: how far it may stick out.
            const auto faces_eye = [&](u32 f, f32 reach) {
                const u32 a = f >> 1;
                const f32 at = a == 0 ? eye.x : a == 1 ? eye.y : eye.z;
                const f32 min = a == 0 ? lo.x : a == 1 ? lo.y : lo.z;
                const f32 dir = a == 0 ? forward.x : a == 1 ? forward.y : forward.z;
                return ortho          ? ((f & 1) == 0 ? dir < 0 : dir > 0)
                       : (f & 1) == 0 ? at > min - reach
                                      : at < min + kEdge + reach;
            };
            if (pass == kFluids) {
                for (u32 first = 0; first < e.fluid_quads;
                     first += std::min(e.fluid_quads - first, kMostQuads)) {
                    draw(e.fluid, 3, first, std::min(e.fluid_quads - first, kMostQuads));
                }
                ++item_count;
                continue;
            }
            if (models) {
                u32 plants = e.plant_quads;
                if (scene.plants > 0) {
                    const auto gap = [](f32 at, f32 low) {
                        return std::max({low - at, at - low - kEdge, 0.0f});
                    };
                    const Vec3 d{gap(eye.x, lo.x), gap(eye.y, lo.y), gap(eye.z, lo.z)};
                    if (d.x * d.x + d.y * d.y + d.z * d.z > scene.plants * scene.plants) {
                        plants = 0;
                    }
                }
                const u32 before = cmd_count;
                const auto part = [&](u32 first, u32 end) {
                    for (; first < end;
                         first += std::min(end - first, kMostQuads)) { // a chunk full of stairs
                        draw(e.models, 2, first, std::min(end - first, kMostQuads));
                    }
                };
                for (u32 f = 0; f < 7; ++f) { // 6: askew ones, seen from anywhere
                    if (f == 6 || faces_eye(f, kModelReach)) {
                        part(e.model_start[f], e.model_start[f + 1]);
                    }
                }
                part(e.model_start[7], e.model_start[7] + plants);
                item_count += cmd_count != before ? 1 : 0;
                continue;
            }
            // Far leaves have no holes that anyone sees, and solid ones cost half as much.
            const Vec3 off{lo.x + kEdge / 2 - eye.x, lo.y + kEdge / 2 - eye.y, lo.z + kEdge / 2 - eye.z};
            const bool dense =
                !scene.cut && off.x * off.x + off.y * off.y + off.z * off.z >= scene.leaves * scene.leaves;
            if (fades && pass == kSolid) {
                continue;
            }
            const u32 first_kind = pass == kSolid || fades ? 0 : dense ? 2 : 1;
            const u32 last_kind = pass == kSolid ? (dense ? 1 : 0) : 2;
            const u32 before = cmd_count;
            for (u32 k = first_kind * 6; k < last_kind * 6 + 6 && e.range.words != 0;
                 ++k) { // faces that look away from the camera are left out
                const u32 kind = k / 6, f = k % 6;
                if (faces_eye(f, 0) && e.face_count[kind][f] != 0) {
                    draw(e.range, 0, e.face_start[kind][f], e.face_count[kind][f]);
                }
            }
            item_count += cmd_count != before ? 1 : 0;
            if (pass == kSolid && e.lid_quads != 0) {
                draw(e.lid, 1, 0, e.lid_quads);
                ++item_count;
            }
        }
    }
    std::memcpy(s.items.mapped, item, item_count * sizeof(Item));
    std::memcpy(s.commands.mapped, cmd, cmd_count * sizeof(VkDrawIndexedIndirectCommand));
    s.items.flush(gpu, 0, item_count * sizeof(Item));
    s.commands.flush(gpu, 0, cmd_count * sizeof(VkDrawIndexedIndirectCommand));
    m_stats.cull_ms = static_cast<f64>(platform::now_ns() - t0) / 1e6;
    return cmd_count;
}

WorldMeshes::Casters WorldMeshes::casters(const Gpu& gpu, u32 slot, u32 map, const Mat4& vp, Vec3 forward,
                                          IVec3 anchor, bool holes) {
    constexpr f32 kEdge = static_cast<f32>(kSize);
    const Mat4 back = inverse(vp);
    Vec3 low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f};
    for (u32 i = 0; i < 8; ++i) {
        const Vec4 p = back * Vec4{(i & 1) != 0 ? 1.0f : -1.0f, (i & 2) != 0 ? 1.0f : -1.0f,
                                   (i & 4) != 0 ? 1.0f : 0.0f, 1.0f};
        low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
    }
    Vec4 planes[6]; // no perspective: w is 1
    for (i32 i = 0; i < 6; ++i) {
        const f32 k = i % 2 == 0 ? 1.0f : -1.0f;
        planes[i] = {k * vp.at(i / 2, 0), k * vp.at(i / 2, 1), k * vp.at(i / 2, 2),
                     k * vp.at(i / 2, 3) + (i == 4 ? 0.0f : 1.0f)}; // z: 0..1
    }
    const auto corner = [&](IVec3 chunk) {
        const IVec3 o = IVec3{chunk.x * kSize, chunk.y * kSize, chunk.z * kSize} - anchor;
        return Vec3{static_cast<f32>(o.x), static_cast<f32>(o.y), static_cast<f32>(o.z)};
    };
    m_casting.clear();
    const auto take = [&](const Entry& e) {
        // Nothing of it sees the sky: neither does the sun see it, and what is above it gives the shadow.
        const bool buried = e.lit && e.light.words == 0 && (e.light_value & 15) == 0;
        if (buried || (e.range.words == 0 && e.model_quads == 0)) {
            return;
        }
        const Vec3 lo = corner(e.chunk);
        for (const Vec4& p : planes) {
            if (p.x * (lo.x + (p.x > 0 ? kEdge : 0)) + p.y * (lo.y + (p.y > 0 ? kEdge : 0)) +
                    p.z * (lo.z + (p.z > 0 ? kEdge : 0)) + p.w <
                0) {
                return;
            }
        }
        m_casting.push_back(&e);
    };
    if (m_grid.empty()) {
        for (const auto& [key, e] : m_chunks) {
            take(e);
        }
    } else {
        const auto cell = [](f32 v, i32 a, i32 from, i32 size) {
            return std::clamp(static_cast<i32>(std::floor(v / kEdge)) + (a >> voxel::kBrickShift) - from, 0,
                              size - 1);
        };
        const IVec3 from{cell(low.x, anchor.x, m_grid_low.x, m_grid_size.x),
                         cell(low.y, anchor.y, m_grid_low.y, m_grid_size.y),
                         cell(low.z, anchor.z, m_grid_low.z, m_grid_size.z)};
        const IVec3 to{cell(high.x, anchor.x, m_grid_low.x, m_grid_size.x),
                       cell(high.y, anchor.y, m_grid_low.y, m_grid_size.y),
                       cell(high.z, anchor.z, m_grid_low.z, m_grid_size.z)};
        for (i32 y = from.y; y <= to.y; ++y) {
            for (i32 z = from.z; z <= to.z; ++z) {
                for (i32 x = from.x; x <= to.x; ++x) {
                    if (const Entry* e =
                            m_grid[static_cast<usize>(x + m_grid_size.x * (z + m_grid_size.z * y))]) {
                        take(*e);
                    }
                }
            }
        }
    }
    m_items.clear();
    m_commands.clear();
    const auto faces_light = [&](u32 f) {
        const u32 a = f >> 1;
        const f32 dir = a == 0 ? forward.x : a == 1 ? forward.y : forward.z;
        return (f & 1) == 0 ? dir < 0 : dir > 0;
    };
    Casters r;
    for (const bool solid : {true, false}) {
        for (const Entry* entry : m_casting) {
            const Entry& e = *entry;
            const IVec3 o = IVec3{e.chunk.x * kSize, e.chunk.y * kSize, e.chunk.z * kSize} - anchor;
            const auto draw = [&](const Range& range, u32 kind, u32 first, u32 count) {
                const u64 data = m_pages[range.page]->buffer.address + u64{range.base} * 4;
                const i32 begin = static_cast<i32>(first * 4);
                if (!m_commands.empty() && m_items.back().data == data) {
                    VkDrawIndexedIndirectCommand& last = m_commands.back();
                    if (last.vertexOffset + static_cast<i32>(last.indexCount / 6 * 4) == begin &&
                        last.indexCount / 6 + count <= kMostQuads) {
                        last.indexCount += count * 6;
                        return;
                    }
                } else {
                    m_items.push_back({{o.x, o.y, o.z}, kind, data, 0, 0, {}});
                }
                m_commands.push_back({count * 6, 1, 0, begin, static_cast<u32>(m_items.size() - 1)});
            };
            const u32 first_kind = solid ? 0 : 1, end_kind = solid ? (holes ? 1 : 2) : (holes ? 2 : 1);
            for (u32 k = first_kind * 6; k < end_kind * 6 && e.range.words != 0; ++k) {
                if (faces_light(k % 6) && e.face_count[k / 6][k % 6] != 0) {
                    draw(e.range, 0, e.face_start[k / 6][k % 6], e.face_count[k / 6][k % 6]);
                }
            }
            for (u32 f = 0; f < 7 && !solid && e.model_quads != 0; ++f) { // without plants
                if (f == 6 || faces_light(f)) {
                    for (u32 first = e.model_start[f]; first < e.model_start[f + 1]; first += kMostQuads) {
                        draw(e.models, 2, first, std::min(e.model_start[f + 1] - first, kMostQuads));
                    }
                }
            }
        }
        (solid ? r.solid : r.all) = static_cast<u32>(m_commands.size());
    }
    if (m_commands.empty()) {
        return {};
    }
    Slot& s = m_caster_slots[slot][map];
    const usize items = m_items.size() * sizeof(Item),
                commands = m_commands.size() * sizeof(VkDrawIndexedIndirectCommand);
    std::string error;
    const auto fill = [&](HostBuffer* b, const void* from, usize bytes, VkBufferUsageFlags usage) {
        if (b->size < bytes) { // the slot's previous frame is done
            b->destroy(gpu);
            if (!b->create(gpu, bytes * 2, usage, &error)) {
                VF_ERROR("render", "draw list of the shadows: {}", error);
                return false;
            }
        }
        std::memcpy(b->mapped, from, bytes);
        b->flush(gpu, 0, bytes);
        return true;
    };
    return fill(&s.items, m_items.data(), items, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) &&
                   fill(&s.commands, m_commands.data(), commands, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT)
               ? r
               : Casters{};
}

} // namespace vf::render
