#include "render/world_meshes.h"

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

constexpr u32 kPageWords = 16u << 20; // 64 MB
constexpr u32 kMaxPages = 24;         // 1.5 GB
constexpr i32 kSize = voxel::kBrickSize;
constexpr u64 kLightBudgetNs = 2'000'000; // of a frame, for chunks that nobody has edited

const voxel::Brick* blocks_of(const world::VoxelWorld& w, IVec3 chunk) {
    const world::Chunk* c = w.resolve(w.find_chunk(chunk));
    const world::ChannelData* d = c ? c->channel(world::kBlocks) : nullptr;
    return d ? d->brick() : nullptr;
}

bool is_glass(const u64* glass, u16 v) {
    return (glass[v >> 6] >> (v & 63) & 1) != 0;
}

} // namespace

namespace {

// Lists the faces of block models among the voxels of a padded chunk and takes them out: the mesher
// sees only cubes.
void take_models(u16* vox, const blocks::WorldBlocks& blocks, const u64* model, const u64* glass,
                 std::vector<mesh::Quad>* out) {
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
                    out->push_back({cell, first + q});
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
    for (auto& [key, e] : m_chunks) {
        free_range(&e.range, frame);
        free_range(&e.lid, frame);
        free_range(&e.models, frame);
        free_range(&e.light, frame);
    }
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
    m_glass = see_through_states(*scene.registry);
    m_traits = world::light_traits(*scene.registry);
    m_blocks = scene.blocks;
    m_model.assign(m_glass.size(), 0);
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
    const world::VoxelWorld& w = *scene.world;
    bool everything = scene.world->take_changes(&m_changed);
    if (m_world != scene.world || m_epoch != scene.epoch || m_states.buffer == VK_NULL_HANDLE) {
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
            m_waiting.insert(voxel::brick_key(w.resolve(h)->coord()));
        }
        m_changed.clear();
        for (const u64 key : m_waiting) {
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
            m_chunks.erase(known);
        }
        for (i32 i = 0; i < 27; ++i) { // faces and AO look across the border
            const IVec3 n = c + IVec3{i % 3 - 1, i / 9 - 1, i / 3 % 3 - 1};
            const u64 k = voxel::brick_key(n);
            if (w.find_chunk(n).valid() && (i == 13 || m_chunks.contains(k))) {
                if ((near >> i & 1) != 0) {
                    (edit ? m_urgent : m_waiting).insert(k);
                }
                if ((reached >> i & 1) != 0) {
                    (edit ? m_dark_urgent : m_dark).insert(k);
                }
            }
        }
        m_lid_changed.insert(key);
        m_lid_changed.insert(voxel::brick_key(c + IVec3{0, -1, 0}));
    }

    do {
        m_order.clear();
        take_nearest(m_urgent, eye, kChunksPerFrame);
        take_nearest(m_waiting, eye, kChunksPerFrame);
        m_jobs.clear();
        for (const u64 key : m_order) {
            if (m_urgent.erase(key) + m_waiting.erase(key) == 0) {
                continue; // in both sets: already taken
            }
            Job j{voxel::brick_from_key(key), key, {}};
            if (!w.find_chunk(j.chunk).valid()) {
                continue;
            }
            for (i32 i = 0; i < 27; ++i) {
                j.around[i] = blocks_of(w, j.chunk + IVec3{i % 3 - 1, i / 9 - 1, i / 3 % 3 - 1});
            }
            m_jobs.push_back(j);
        }
        mesh_batch(gpu, scene, pool, frame);
    } while (all && !(m_urgent.empty() && m_waiting.empty()));
    update_lids(gpu, scene, pool, frame);
    update_light(gpu, scene, eye, all, pool, frame);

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
    m_stats.pending = static_cast<u32>(m_urgent.size() + m_waiting.size());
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
                mesh::BrickMesh* out = c.self->m_results[i].get();
                if (!c.self->m_jobs[i].around[13]) { // only air
                    out->quads.clear();
                    c.self->m_details[i].clear();
                    continue;
                }
                mesh::gather(c.self->m_jobs[i].around, s);
                c.self->m_details[i].clear();
                if (c.self->m_blocks->has_models()) {
                    take_models(s->voxels, *c.self->m_blocks, c.self->m_model.data(), c.self->m_glass.data(),
                                &c.self->m_details[i]);
                }
                mesh::mesh_brick(s, out, c.self->m_glass.data());
            }
        },
        &ctx);
    for (u32 i = 0; i < count; ++i) {
        const mesh::BrickMesh& r = *m_results[i];
        Entry& e = m_chunks[m_jobs[i].key];
        e.chunk = m_jobs[i].chunk;
        if (!e.lit) {
            m_dark.insert(m_jobs[i].key);
        }
        free_range(&e.models, frame);
        e.model_quads = 0;
        if (!m_details[i].empty() && store(gpu, nullptr, 0, m_details[i], &e.models)) {
            e.model_quads = static_cast<u32>(m_details[i].size());
        }
        free_range(&e.range, frame);
        if (r.empty() || !store(gpu, r.occupancy, mesh::kOccupancyWords, r.quads, &e.range)) {
            continue;
        }
        std::memcpy(e.face_start, r.face_start, sizeof(e.face_start));
        std::memcpy(e.face_count, r.face_count, sizeof(e.face_count));
    }
    m_stats.meshed += count;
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

void WorldMeshes::light_chunk(LightJob& job, LightWork& work) const {
    for (i32 k = 0; k < 9; ++k) {
        const i32 dx = k % 3 - 1, dz = k / 3 - 1;
        const i32 x0 = std::max(dx * 32 + 16, 0), x1 = std::min(dx * 32 + 48, 64);
        const i32 z0 = std::max(dz * 32 + 16, 0), z1 = std::min(dz * 32 + 48, 64);
        for (i32 z = z0; z < z1; ++z) {
            std::fill(&work.roof[z * 64 + x0], &work.roof[z * 64 + x0] + (x1 - x0), -16);
        }
        for (i32 y = job.chunk.y - 1; y <= m_top_y; ++y) { // the highest one wins
            const auto it = m_roofs.find(voxel::brick_key({job.chunk.x + dx, y, job.chunk.z + dz}));
            if (it == m_roofs.end()) {
                continue;
            }
            const i32 base = (y - job.chunk.y) * 32;
            for (i32 z = z0; z < z1; ++z) {
                const u8* top = it->second->top + (z - dz * 32 - 16) * 32;
                for (i32 x = x0; x < x1; ++x) {
                    const u8 t = top[x - dx * 32 - 16];
                    work.roof[z * 64 + x] = t != 0 ? base + t : work.roof[z * 64 + x];
                }
            }
        }
    }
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
                               u64 frame) {
    const u64 t0 = platform::now_ns();
    const world::VoxelWorld& w = *scene.world;
    do {
        m_order.clear();
        // Chunks without faces are not lit.
        const auto useless = [&](u64 key) {
            const auto it = m_chunks.find(key);
            return it == m_chunks.end() || !it->second.drawn();
        };
        std::erase_if(m_dark, useless);
        std::erase_if(m_dark_urgent, useless);
        // One chunk per thread at a time: edits first and all of them, the rest while there is time.
        const usize batch = all ? usize{kLightPerFrame} * 4 : pool.thread_count();
        take_nearest(m_dark_urgent, eye, batch);
        take_nearest(m_dark, eye, batch);
        m_light_jobs.resize(std::max(m_light_jobs.size(), m_order.size()));
        u32 count = 0;
        for (const u64 key : m_order) {
            if (m_dark_urgent.erase(key) + m_dark.erase(key) == 0) {
                continue;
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
                    c.self->light_chunk(c.self->m_light_jobs[i], *c.self->m_light_work[begin / c.grain]);
                }
            },
            &ctx);
        for (u32 i = 0; i < count; ++i) {
            LightJob& j = m_light_jobs[i];
            Entry& e = m_chunks[j.key];
            free_range(&e.light, frame);
            e.light_value = j.words.empty() ? j.value : u16{15};
            e.lit = true;
            if (!j.words.empty()) {
                (void)store(gpu, j.words.data(), static_cast<u32>(j.words.size()), {}, &e.light);
            }
        }
        m_stats.lit += count;
    } while (all || (m_stats.lit < kLightPerFrame &&
                     (!m_dark_urgent.empty() || platform::now_ns() - t0 < kLightBudgetNs)));
    m_stats.dark = static_cast<u32>(m_dark_urgent.size() + m_dark.size());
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
                      Vec3 forward, IVec3 anchor) {
    Slot& s = m_slots[slot];
    const usize items = m_chunks.size() * 3 + 1, commands = m_chunks.size() * 5 + 1;
    std::string error;
    if (s.items.size < items * sizeof(Item)) { // the slot's previous frame is done
        s.items.destroy(gpu);
        if (!s.items.create(gpu, items * 2 * sizeof(Item), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &error)) {
            VF_ERROR("render", "draw list of the world: {}", error);
            return 0;
        }
    }
    if (s.commands.size < commands * sizeof(VkDrawIndirectCommand)) {
        s.commands.destroy(gpu);
        if (!s.commands.create(gpu, commands * 2 * sizeof(VkDrawIndirectCommand),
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
    VkDrawIndirectCommand* cmd = m_commands.data();
    u32 item_count = 0, cmd_count = 0;
    m_stats.chunks = m_stats.visible = m_stats.models = 0;
    m_stats.quads = m_stats.quads_drawn = 0;
    constexpr f32 kEdge = static_cast<f32>(kSize);
    for (const auto& [key, e] : m_chunks) {
        if (!e.drawn()) {
            continue;
        }
        ++m_stats.chunks;
        for (const u32 n : e.face_count) {
            m_stats.quads += e.range.words != 0 ? n : 0;
        }
        m_stats.quads += e.model_quads;
        m_stats.models += e.model_quads;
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
        ++m_stats.visible;
        const auto draw = [&](const Range& r, u32 kind, u32 first, u32 count) {
            const u32 begin = first * 6;
            if (cmd_count > 0 && cmd[cmd_count - 1].firstInstance == item_count &&
                cmd[cmd_count - 1].firstVertex + cmd[cmd_count - 1].vertexCount == begin) {
                cmd[cmd_count - 1].vertexCount += count * 6;
            } else {
                const auto address = [&](const Range& x) {
                    return x.words == 0 ? u64{0} : m_pages[x.page]->buffer.address + u64{x.base} * 4;
                };
                Item it{{o.x, o.y, o.z}, kind, address(r), address(e.light), e.light_value, {}};
                std::memcpy(&item[item_count], &it, sizeof(it));
                cmd[cmd_count++] = {count * 6, 1, begin, item_count};
            }
            m_stats.quads_drawn += count;
        };
        const u32 before = cmd_count;
        for (u32 f = 0; f < 6 && e.range.words != 0;
             ++f) { // faces that look away from the camera are left out
            const u32 a = f >> 1;
            const f32 at = a == 0 ? eye.x : a == 1 ? eye.y : eye.z;
            const f32 min = a == 0 ? lo.x : a == 1 ? lo.y : lo.z;
            const f32 dir = a == 0 ? forward.x : a == 1 ? forward.y : forward.z;
            const bool seen = ortho          ? ((f & 1) == 0 ? dir < 0 : dir > 0)
                              : (f & 1) == 0 ? at > min
                                             : at < min + kEdge;
            if (seen && e.face_count[f] != 0) {
                draw(e.range, 0, e.face_start[f], e.face_count[f]);
            }
        }
        item_count += cmd_count != before ? 1 : 0;
        if (e.lid_quads != 0) {
            draw(e.lid, 1, 0, e.lid_quads);
            ++item_count;
        }
        if (e.model_quads != 0) {
            draw(e.models, 2, 0, e.model_quads);
            ++item_count;
        }
    }
    std::memcpy(s.items.mapped, item, item_count * sizeof(Item));
    std::memcpy(s.commands.mapped, cmd, cmd_count * sizeof(VkDrawIndirectCommand));
    s.items.flush(gpu, 0, item_count * sizeof(Item));
    s.commands.flush(gpu, 0, cmd_count * sizeof(VkDrawIndirectCommand));
    return cmd_count;
}

} // namespace vf::render
