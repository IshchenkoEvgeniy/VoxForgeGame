#include "worldgen/streamer.h"

#include "vf/vf_api.h"

#include "core/assert.h"
#include "core/profiler.h"
#include "voxel/volume.h"

#include <algorithm>
#include <format>

namespace vf::worldgen {
namespace {

i32 distance2(IVec3 d) {
    return d.x * d.x + d.y * d.y + d.z * d.z;
}

// A cylinder of chunks, nearest first; ties by Y, Z, X.
std::vector<IVec3> cylinder(i32 radius, i32 height) {
    std::vector<IVec3> out;
    for (i32 y = -height; y <= height; ++y) {
        for (i32 z = -radius; z <= radius; ++z) {
            for (i32 x = -radius; x <= radius; ++x) {
                if (x * x + z * z <= radius * radius) {
                    out.push_back({x, y, z});
                }
            }
        }
    }
    std::stable_sort(out.begin(), out.end(), [](IVec3 a, IVec3 b) { return distance2(a) < distance2(b); });
    return out;
}

} // namespace

void Streamer::rewind() {
    for (Source& s : m_sources) {
        s.cursor = 0;
    }
    m_moved = true;
}

void Streamer::restart(jobs::Pool& pool) {
    for (auto& batch : m_batches) {
        for (const auto& job : batch) {
            job->cancelled.store(true, std::memory_order_relaxed);
        }
    }
    for (auto& batch : m_batches) {
        for (const auto& job : batch) {
            pool.wait(job->handle);
        }
        batch.clear();
    }
    m_flying.clear();
    rewind();
}

void Streamer::set_generator(const Terrain* terrain, u64 seed, jobs::Pool& pool) {
    restart(pool);
    m_terrain = terrain;
    m_seed = seed;
}

bool Streamer::set_source(const Interest& s, std::string* error) {
    if (s.radius < 0 || s.radius > kMaxRadius || s.height < 0 || s.height > kMaxRadius) {
        *error = std::format("radius and height must be 0..{} chunks", kMaxRadius);
        return false;
    }
    auto it =
        std::lower_bound(m_sources.begin(), m_sources.end(), s.name,
                         [](const Source& a, const std::string& name) { return a.interest.name < name; });
    const bool exists = it != m_sources.end() && it->interest.name == s.name;
    if (!exists && m_sources.size() >= kMaxSources) {
        *error = std::format("there are already {} sources of interest", kMaxSources);
        return false;
    }
    const bool same_shape = exists && it->interest.radius == s.radius && it->interest.height == s.height;
    const IVec3 chunk = world::VoxelWorld::chunk_of(s.pos);
    if (!same_shape) {
        std::vector<IVec3> offsets = cylinder(s.radius, s.height);
        usize total = offsets.size();
        for (const Source& o : m_sources) {
            total += o.interest.name == s.name ? 0 : o.offsets.size();
        }
        if (total > kMaxWanted) {
            *error = std::format("the sources would keep {} chunks loaded, the limit is {}: use a smaller "
                                 "radius or height",
                                 total, kMaxWanted);
            return false;
        }
        if (!exists) {
            it = m_sources.insert(it, Source{});
        }
        it->offsets = std::move(offsets);
    }
    if (!same_shape || it->chunk != chunk) {
        it->cursor = 0;
        m_moved = true;
    }
    it->interest = s;
    it->chunk = chunk;
    return true;
}

bool Streamer::remove_source(std::string_view name) {
    const auto it = std::find_if(m_sources.begin(), m_sources.end(),
                                 [&](const Source& s) { return s.interest.name == name; });
    if (it == m_sources.end()) {
        return false;
    }
    m_sources.erase(it);
    m_moved = true;
    return true;
}

std::vector<Interest> Streamer::sources() const {
    std::vector<Interest> out;
    for (const Source& s : m_sources) {
        out.push_back(s.interest);
    }
    return out;
}

bool Streamer::idle() const {
    return m_flying.empty() && std::all_of(m_sources.begin(), m_sources.end(),
                                           [](const Source& s) { return s.cursor == s.offsets.size(); });
}

bool Streamer::wanted(IVec3 c, i32 margin) const {
    return std::any_of(m_sources.begin(), m_sources.end(), [&](const Source& s) {
        const i64 x = c.x - s.chunk.x, y = c.y - s.chunk.y, z = c.z - s.chunk.z;
        const i64 r = s.interest.radius + margin, h = s.interest.height + margin;
        return x * x + z * z <= r * r && y <= h && y >= -h;
    });
}

void Streamer::land(world::VoxelWorld& world, jobs::Pool& pool) {
    auto& batch = m_batches[m_tick % kLatency];
    for (const auto& job : batch) {
        pool.wait(job->handle);
        if (job->cancelled.load(std::memory_order_relaxed)) {
            continue;
        }
        m_flying.erase(voxel::brick_key(job->coord));
        // Refused if a command has created this chunk meanwhile: that one stays.
        m_stats.generated += world.insert_chunk(std::move(job->chunk));
    }
    batch.clear();
}

void Streamer::cancel_unwanted() {
    for (auto& batch : m_batches) {
        for (const auto& job : batch) {
            if (!job->cancelled.load(std::memory_order_relaxed) && !wanted(job->coord, kKeepMargin)) {
                job->cancelled.store(true, std::memory_order_relaxed);
                m_flying.erase(voxel::brick_key(job->coord)); // may be requested anew
                ++m_stats.cancelled;
            }
        }
    }
}

void Streamer::unload(world::VoxelWorld& world) {
    const u32 slots = world.slot_count();
    u32 done = 0;
    for (u32 i = 0; i < std::min(slots, kScanPerTick) && done < kUnloadsPerTick; ++i) {
        m_unload_slot = m_unload_slot + 1 < slots ? m_unload_slot + 1 : 0;
        const world::ChunkHandle h = world.handle_at(m_unload_slot);
        const world::Chunk* c = world.resolve(h);
        if (!c || wanted(c->coord(), kKeepMargin)) {
            continue;
        }
        if (c->modified()) {
            world.park_chunk(h); // cannot be generated again
            ++m_stats.parked;
        } else {
            (void)world.remove_chunk(h);
            ++m_stats.unloaded;
        }
        ++done;
    }
}

void Streamer::request(world::VoxelWorld& world, jobs::Pool& pool) {
    auto& batch = m_batches[m_tick % kLatency]; // landed just now: empty
    u32 loads = 0, scanned = 0;
    for (bool progress = true; progress;) {
        progress = false;
        for (Source& s : m_sources) { // in turns, one chunk each
            while (s.cursor < s.offsets.size()) {
                if (loads == kLoadsPerTick || scanned == kScanPerTick) {
                    return;
                }
                const IVec3 c = s.chunk + s.offsets[s.cursor++];
                ++scanned;
                if (!world.chunk_in_world(c) || world.find_chunk(c).valid() ||
                    m_flying.contains(voxel::brick_key(c))) {
                    continue;
                }
                if (world.unpark_chunk(c)) {
                    ++m_stats.restored;
                } else if (m_terrain) {
                    auto job = std::make_unique<Job>();
                    job->terrain = m_terrain;
                    job->channels = &m_channels;
                    job->seed = m_seed;
                    job->coord = c;
                    job->handle = pool.spawn(
                        VF_PRIORITY_NORMAL,
                        [](void* user) {
                            Job& j = *static_cast<Job*>(user);
                            if (!j.cancelled.load(std::memory_order_relaxed)) {
                                j.chunk = generate_chunk(*j.terrain, j.seed, *j.channels, j.coord);
                            }
                        },
                        job.get());
                    batch.push_back(std::move(job));
                    m_flying.insert(voxel::brick_key(c));
                } else {
                    continue;
                }
                ++loads;
                progress = true;
                break;
            }
        }
    }
}

void Streamer::tick(world::VoxelWorld& world, jobs::Pool& pool) {
    VF_PROFILE_SCOPE("streaming");
    if (m_moved) {
        cancel_unwanted();
        m_moved = false;
    }
    land(world, pool);
    if (!m_sources.empty()) { // without sources the loaded set belongs to the commands
        unload(world);
        request(world, pool);
    }
    ++m_tick;
}

u32 Streamer::load_box(world::VoxelWorld& world, jobs::Pool& pool, const IBox& chunks) {
    VF_PROFILE_SCOPE("load box");
    struct Work {
        const Streamer* self;
        std::vector<IVec3> coords;
        std::vector<std::unique_ptr<world::Chunk>> out;
    } work{this, {}, {}};
    u32 loaded = 0;
    for (i32 y = chunks.min.y; y <= chunks.max.y; ++y) {
        for (i32 z = chunks.min.z; z <= chunks.max.z; ++z) {
            for (i32 x = chunks.min.x; x <= chunks.max.x; ++x) {
                const IVec3 c{x, y, z};
                if (!world.chunk_in_world(c) || world.find_chunk(c).valid()) {
                    continue;
                }
                if (world.unpark_chunk(c)) {
                    ++m_stats.restored;
                    ++loaded;
                } else if (m_terrain) {
                    work.coords.push_back(c);
                }
            }
        }
    }
    work.out.resize(work.coords.size());
    pool.parallel_for(
        static_cast<u32>(work.coords.size()), 4,
        [](u32 begin, u32 end, void* user) {
            Work& w = *static_cast<Work*>(user);
            for (u32 i = begin; i < end; ++i) {
                w.out[i] =
                    generate_chunk(*w.self->m_terrain, w.self->m_seed, w.self->m_channels, w.coords[i]);
            }
        },
        &work);
    for (auto& c : work.out) {
        VF_VERIFY(world.insert_chunk(std::move(c)), "the place was free");
    }
    m_stats.generated += work.out.size();
    return loaded + static_cast<u32>(work.out.size());
}

} // namespace vf::worldgen
