#include "render/model_meshes.h"

#include "core/log.h"
#include "jobs/pool.h"
#include "model/model.h"
#include "platform/platform.h"
#include "voxel/volume.h"

#include <algorithm>
#include <cstring>
#include <span>

namespace vf::render {
namespace {

constexpr u32 kInitialArenaWords = 8u << 20; // 32 MB: a 256³ model needs a few MB
constexpr u32 kMaxBricksPerUpdate = 1024;    // bounded work per frame; the rest waits
constexpr u32 kMaxArenaWords = 512u << 20;   // 2 GB

struct MeshCtx {
    const void* jobs;
    std::unique_ptr<mesh::BrickMesh>* results;
    std::unique_ptr<mesh::Scratch>* scratch;
    u32 grain;
    const u64* glass;
};

} // namespace

ModelMeshes::ModelMeshes() = default;
ModelMeshes::~ModelMeshes() = default;

bool ModelMeshes::init(const Gpu& gpu, std::string* error) {
    if (!m_arena.create(gpu, usize{kInitialArenaWords} * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, error)) {
        return false;
    }
    m_alloc.reset(kInitialArenaWords);
    return true;
}

void ModelMeshes::shutdown(const Gpu& gpu) {
    for (Retired& r : m_retired) {
        r.buffer.destroy(gpu);
    }
    m_retired.clear();
    m_arena.destroy(gpu);
    m_parts.clear();
    m_draws.clear();
    m_doc = 0;
}

void ModelMeshes::free_part(PartCache& pc, u64 frame) {
    for (const auto& [key, e] : pc.bricks) {
        m_alloc.free_later(e.base, e.words, frame);
    }
    pc.bricks.clear();
    pc.pending.clear();
}

void ModelMeshes::clear_all(u64 frame) {
    for (auto& [id, pc] : m_parts) {
        free_part(pc, frame);
    }
    m_parts.clear();
}

bool ModelMeshes::grow(const Gpu& gpu, u32 min_words, u64 frame) {
    // A bigger arena; everything is remeshed into it (the old one may still be read by frames in
    // flight, so it is retired, not destroyed).
    u64 grown = u64{m_alloc.capacity()} * 2;
    while (grown < u64{min_words} * 2) {
        grown *= 2;
    }
    const u32 words = static_cast<u32>(std::min<u64>(grown, kMaxArenaWords));
    if (words < min_words || words <= m_alloc.capacity()) {
        return false;
    }
    HostBuffer bigger;
    std::string error;
    if (!bigger.create(gpu, usize{words} * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, &error)) {
        VF_ERROR("render", "model meshes: {}", error);
        return false;
    }
    m_retired.push_back({m_arena, frame});
    m_arena = bigger;
    m_alloc.reset(words);
    m_parts.clear(); // the next update retracks every part and meshes it again
    VF_INFO("render", "model mesh arena grown to {} MB", usize{words} * 4 / (1024 * 1024));
    return true;
}

void ModelMeshes::update(const Gpu& gpu, model::Model* model, u32 doc, jobs::Pool& pool, u64 frame,
                         u64 completed) {
    m_sources.clear();
    if (model) {
        std::vector<u64> glass = model::glass_mask(*model);
        if (glass != m_glass) {
            m_glass = std::move(glass);
            ++m_glass_version;
        }
        for (model::Part& part : model->parts) {
            m_sources.push_back({part.id, &part.shown(), part.offset, part.visible,
                                 (&part.shown() == &part.volume ? 0u : 1u) | m_glass_version << 1});
        }
    }
    update_sources(gpu, m_sources, model ? doc : 0, pool, frame, completed,
                   m_glass.empty() ? nullptr : m_glass.data());
}

void ModelMeshes::update_sources(const Gpu& gpu, std::span<const MeshSource> sources, u32 doc,
                                 jobs::Pool& pool, u64 frame, u64 completed, const u64* glass) {
    const u64 t0 = platform::now_ns();
    m_alloc.release_until(completed);
    for (usize i = 0; i < m_retired.size();) {
        if (m_retired[i].frame <= completed) {
            m_retired[i].buffer.destroy(gpu);
            m_retired[i] = m_retired.back();
            m_retired.pop_back();
        } else {
            ++i;
        }
    }
    m_stats.meshed = 0;
    if (doc == 0 || doc != m_doc) {
        clear_all(frame);
        m_doc = doc;
    }
    m_draws.clear();
    if (doc == 0) {
        m_stats = MeshStats{};
        m_stats.arena_bytes = usize{m_alloc.capacity()} * 4;
        return;
    }

    // Parts gone from the model.
    for (auto it = m_parts.begin(); it != m_parts.end();) {
        if (std::none_of(sources.begin(), sources.end(),
                         [&](const MeshSource& s) { return s.id == it->first; })) {
            free_part(it->second, frame);
            it = m_parts.erase(it);
        } else {
            ++it;
        }
    }
    // Changed bricks and their neighbours become pending.
    std::vector<u64> changed;
    for (const MeshSource& part : sources) {
        auto [it, inserted] = m_parts.try_emplace(part.id);
        PartCache& pc = it->second;
        if (inserted || pc.variant != part.variant || !part.volume->tracking_changes()) {
            free_part(pc, frame);
            pc.variant = part.variant;
            part.volume->track_changes(true); // every brick counts as changed
        }
        part.volume->take_changes(&changed);
        if (changed.empty()) {
            continue;
        }
        const usize before = pc.pending.size();
        for (const u64 key : changed) {
            const IVec3 b = voxel::brick_from_key(key);
            for (i32 dy = -1; dy <= 1; ++dy) {
                for (i32 dz = -1; dz <= 1; ++dz) {
                    for (i32 dx = -1; dx <= 1; ++dx) {
                        pc.pending.push_back(voxel::brick_key(b + IVec3{dx, dy, dz}));
                    }
                }
            }
        }
        std::sort(pc.pending.begin() + static_cast<std::ptrdiff_t>(before), pc.pending.end());
        std::inplace_merge(pc.pending.begin(), pc.pending.begin() + static_cast<std::ptrdiff_t>(before),
                           pc.pending.end());
        pc.pending.erase(std::unique(pc.pending.begin(), pc.pending.end()), pc.pending.end());
    }

    // Jobs: pending bricks that exist; absent ones just drop their mesh.
    m_jobs.clear();
    for (const MeshSource& part : sources) {
        PartCache& pc = m_parts[part.id];
        usize taken = 0;
        for (; taken < pc.pending.size() && m_jobs.size() < kMaxBricksPerUpdate; ++taken) {
            const u64 key = pc.pending[taken];
            const IVec3 b = voxel::brick_from_key(key);
            if (part.volume->find_brick(b)) {
                m_jobs.push_back({part.volume, b, part.id, key});
            } else if (auto e = pc.bricks.find(key); e != pc.bricks.end()) {
                m_alloc.free_later(e->second.base, e->second.words, frame);
                pc.bricks.erase(e);
            }
        }
        pc.pending.erase(pc.pending.begin(), pc.pending.begin() + static_cast<std::ptrdiff_t>(taken));
    }

    if (!m_jobs.empty()) {
        const u32 count = static_cast<u32>(m_jobs.size());
        const u32 chunks = std::min(count, pool.thread_count() * 2);
        const u32 grain = (count + chunks - 1) / chunks;
        while (m_results.size() < count) {
            m_results.push_back(std::make_unique<mesh::BrickMesh>());
        }
        while (m_scratch.size() < (count + grain - 1) / grain) {
            m_scratch.push_back(std::make_unique<mesh::Scratch>());
        }
        MeshCtx ctx{&m_jobs, m_results.data(), m_scratch.data(), grain, glass};
        pool.parallel_for(
            count, grain,
            [](u32 begin, u32 end, void* user) {
                const MeshCtx& c = *static_cast<const MeshCtx*>(user);
                const auto& jobs = *static_cast<const std::vector<Job>*>(c.jobs);
                mesh::Scratch* s = c.scratch[begin / c.grain].get();
                for (u32 i = begin; i < end; ++i) {
                    mesh::gather(*jobs[i].volume, jobs[i].brick, s);
                    mesh::mesh_brick(s, c.results[i].get(), c.glass);
                }
            },
            &ctx);

        // Upload (main thread): replace each brick's range.
        u32 lo = ~0u, hi = 0;
        bool overflow = false;
        for (u32 i = 0; i < count && !overflow; ++i) {
            const Job& j = m_jobs[i];
            const mesh::BrickMesh& r = *m_results[i];
            PartCache& pc = m_parts[j.part];
            if (auto e = pc.bricks.find(j.key); e != pc.bricks.end()) {
                m_alloc.free_later(e->second.base, e->second.words, frame);
                pc.bricks.erase(e);
            }
            if (r.empty()) {
                continue;
            }
            const u32 words = mesh::kOccupancyWords + static_cast<u32>(r.quads.size()) * 2;
            const u32 base = m_alloc.alloc(words);
            if (base == ~0u) {
                overflow = true;
                if (!grow(gpu, m_alloc.used() + words, frame)) {
                    VF_ERROR("render", "model meshes do not fit into GPU memory ({} MB)",
                             usize{kMaxArenaWords} * 4 / (1024 * 1024));
                }
                break;
            }
            u32* dst = reinterpret_cast<u32*>(m_arena.mapped) + base;
            std::memcpy(dst, r.occupancy, sizeof(r.occupancy));
            std::memcpy(dst + mesh::kOccupancyWords, r.quads.data(), r.quads.size() * sizeof(mesh::Quad));
            Entry e;
            e.base = base;
            e.words = words;
            std::memcpy(e.face_start, r.face_start, sizeof(e.face_start));
            std::memcpy(e.face_count, r.face_count, sizeof(e.face_count));
            pc.bricks.emplace(j.key, e);
            lo = std::min(lo, base);
            hi = std::max(hi, base + words);
        }
        if (!overflow && hi > lo) {
            m_arena.flush(gpu, usize{lo} * 4, usize{hi - lo} * 4);
        }
        m_stats.meshed = overflow ? 0 : count;
        if (overflow) {
            m_draws.clear();
            m_stats.mesh_ms = static_cast<f64>(platform::now_ns() - t0) / 1e6;
            return; // remeshed into the new arena from the next frame on
        }
    }

    // Draw list in a fixed order: parts as in the outliner, bricks by key.
    m_stats.bricks = 0;
    m_stats.quads = 0;
    m_stats.pending = 0;
    std::vector<u64>& keys = changed; // reused as scratch
    for (const MeshSource& part : sources) {
        PartCache& pc = m_parts[part.id];
        m_stats.pending += static_cast<u32>(pc.pending.size());
        keys.clear();
        for (const auto& [key, e] : pc.bricks) {
            keys.push_back(key);
        }
        std::sort(keys.begin(), keys.end());
        for (const u64 key : keys) {
            const Entry& e = pc.bricks.at(key);
            const IVec3 b = voxel::brick_from_key(key);
            BrickDraw d;
            d.part = part.id;
            d.origin = IVec3{b.x * voxel::kBrickSize, b.y * voxel::kBrickSize, b.z * voxel::kBrickSize} +
                       part.offset;
            d.base = e.base;
            std::memcpy(d.face_start, e.face_start, sizeof(d.face_start));
            std::memcpy(d.face_count, e.face_count, sizeof(d.face_count));
            m_draws.push_back(d);
            if (!part.visible) {
                continue;
            }
            ++m_stats.bricks;
            for (const u32 c : e.face_count) {
                m_stats.quads += c;
            }
        }
    }
    m_stats.arena_bytes = usize{m_alloc.capacity()} * 4;
    m_stats.arena_used_bytes = usize{m_alloc.used()} * 4;
    m_stats.mesh_ms = static_cast<f64>(platform::now_ns() - t0) / 1e6;
}

} // namespace vf::render
