#include "world/edits.h"

#include "core/assert.h"
#include "core/profiler.h"
#include "voxel/volume.h"

#include <algorithm>

namespace vf::world {
namespace {

using voxel::kBrickMask;

u32 local_of(IVec3 p) {
    return voxel::local_index(static_cast<u32>(p.x & kBrickMask), static_cast<u32>(p.y & kBrickMask),
                              static_cast<u32>(p.z & kBrickMask));
}

voxel::LocalBox local_box(const IBox& b) {
    const auto l = [](i32 v) { return static_cast<u8>(v & kBrickMask); };
    return {l(b.min.x), l(b.min.y), l(b.min.z), l(b.max.x), l(b.max.y), l(b.max.z)};
}

u64 unit_key(ChunkHandle h, ChannelId ch) {
    static_assert(kMaxChannels <= 64);
    return u64{h.slot} << 6 | ch;
}

} // namespace

void EditBuffer::add(const VoxelEdit* edits, u32 n) {
    if (n == 0) {
        return;
    }
    if (m_runs.empty() || m_runs.back().boxes) {
        m_runs.push_back({false, static_cast<u32>(m_points.size()), 0});
    }
    m_points.insert(m_points.end(), edits, edits + n);
    m_runs.back().count += n;
}

void EditBuffer::fill(const BoxEdit& edit) {
    if (edit.box.empty()) {
        return;
    }
    if (m_runs.empty() || !m_runs.back().boxes) {
        m_runs.push_back({true, static_cast<u32>(m_boxes.size()), 0});
    }
    m_boxes.push_back(edit);
    ++m_runs.back().count;
}

void EditBuffer::clear() {
    m_points.clear();
    m_boxes.clear();
    m_runs.clear();
}

// ---- ChangeLog ----

ChangeLog::Entry& ChangeLog::entry(ChunkHandle chunk, u64 chunk_key, ChannelId channel) {
    Entry& e = m_entries[unit_key(chunk, channel)];
    if (!(e.chunk == chunk)) { // new, or the slot now holds another chunk
        e = Entry{};
        e.chunk = chunk;
        e.chunk_key = chunk_key;
        e.channel = channel;
    }
    return e;
}

void ChangeLog::to_copy(Entry& e, const Chunk& chunk, const ChannelRegistry& channels) {
    if (e.before) {
        return;
    }
    const ChannelData* now = chunk.channel(e.channel);
    e.before = now ? std::make_unique<ChannelData>(*now) : std::make_unique<ChannelData>(channels[e.channel]);
    for (usize i = e.olds.size(); i-- > 0;) { // newest first: ends with the oldest value
        (void)e.before->exchange(e.olds[i].idx, e.olds[i].value);
    }
    e.olds = {};
}

std::vector<const ChangeLog::Entry*> ChangeLog::sorted() const {
    std::vector<const Entry*> out;
    out.reserve(m_entries.size());
    for (const auto& [key, e] : m_entries) {
        out.push_back(&e);
    }
    std::sort(out.begin(), out.end(), [](const Entry* a, const Entry* b) {
        return a->chunk_key != b->chunk_key ? a->chunk_key < b->chunk_key : a->channel < b->channel;
    });
    return out;
}

void ChangeLog::collect(const VoxelWorld& world, const Entry& e, std::vector<VoxelChange>* out) {
    const Chunk* chunk = world.resolve(e.chunk);
    if (!chunk) {
        return;
    }
    const ChannelRegistry& channels = world.channels();
    const IVec3 c = chunk->coord();
    const auto emit = [&](u32 idx, u32 old) {
        const u32 now = chunk->get(channels, e.channel, idx);
        if (now != old) {
            const IVec3 local{static_cast<i32>(idx & 31u), static_cast<i32>(idx >> 10),
                              static_cast<i32>(idx >> 5 & 31u)};
            const IVec3 origin{c.x * voxel::kBrickSize, c.y * voxel::kBrickSize, c.z * voxel::kBrickSize};
            out->push_back({origin + local, e.channel, old, now});
        }
    };
    if (e.before) {
        for (u32 i = 0; i < voxel::kBrickVolume; ++i) {
            emit(i, e.before->get(i));
        }
        return;
    }
    std::vector<Old> olds = e.olds;
    std::stable_sort(olds.begin(), olds.end(), [](const Old& a, const Old& b) { return a.idx < b.idx; });
    for (usize i = 0; i < olds.size(); ++i) {
        if (i == 0 || olds[i].idx != olds[i - 1].idx) {
            emit(olds[i].idx, olds[i].value);
        }
    }
}

// ---- EditApplier ----

u32 EditApplier::unit_of(VoxelWorld& world, ChunkHandle h, ChannelId ch, std::span<const LogTarget> logs) {
    const auto [it, inserted] = m_unit_of.try_emplace(unit_key(h, ch), static_cast<u32>(m_units.size()));
    if (inserted) {
        Unit u{};
        u.chunk = world.resolve(h);
        u.channel = ch;
        u.chunk->reserve_channels(m_channels->count()); // units of one chunk run in parallel
        for (const LogTarget& t : logs) {
            if (t.channels >> ch & 1) {
                u.logs[u.log_count++] = &t.log->entry(h, voxel::brick_key(u.chunk->coord()), ch);
            }
        }
        m_units.push_back(u);
    }
    return it->second;
}

void EditApplier::run_unit(Unit& u) const {
    const ChannelRegistry& channels = *m_channels;
    const auto write = [&](u32 idx, u32 value) {
        const u32 old = u.chunk->exchange(channels, u.channel, idx, value);
        if (old == value) {
            return;
        }
        ++u.changed;
        for (u32 l = 0; l < u.log_count; ++l) {
            ChangeLog::Entry& e = *u.logs[l];
            if (!e.before) {
                e.olds.push_back({static_cast<u16>(idx), old});
                if (e.olds.size() > ChangeLog::kMaxListed) {
                    ChangeLog::to_copy(e, *u.chunk, channels);
                }
            }
        }
    };
    for (u32 i = u.first; i < u.first + u.count; ++i) {
        const Item& it = m_sorted[i];
        const voxel::LocalBox& b = it.box;
        if (it.point) {
            write(voxel::local_index(b.x0, b.y0, b.z0), it.value);
            continue;
        }
        const u32 volume = (b.x1 - b.x0 + 1u) * (b.y1 - b.y0 + 1u) * (b.z1 - b.z0 + 1u);
        if (volume <= 64) {
            for (u32 y = b.y0; y <= b.y1; ++y) {
                for (u32 z = b.z0; z <= b.z1; ++z) {
                    for (u32 x = b.x0; x <= b.x1; ++x) {
                        write(voxel::local_index(x, y, z), it.value);
                    }
                }
            }
            continue;
        }
        if (u.log_count > 0) { // the copy is not worth it if nothing changes
            if (u.chunk->count_equal(channels, u.channel, b, it.value) == volume) {
                continue;
            }
            for (u32 l = 0; l < u.log_count; ++l) {
                ChangeLog::to_copy(*u.logs[l], *u.chunk, channels);
            }
        }
        u.changed += u.chunk->fill(channels, u.channel, b, it.value);
    }
}

EditStats EditApplier::apply(VoxelWorld& world, std::span<const EditBuffer* const> buffers,
                             std::span<const LogTarget> logs, jobs::Pool* pool) {
    VF_PROFILE_SCOPE("voxel edits");
    VF_ASSERT(logs.size() <= kMaxLogs, "too many change logs");
    EditStats stats;
    m_channels = &world.channels();
    m_units.clear();
    m_unit_of.clear();
    m_items.clear();

    // Split the edits by chunk and channel (serial: cheap, and it creates everything that is shared).
    IVec3 last_chunk{};
    ChunkHandle last_handle{};
    ChannelId last_channel = 0;
    u32 last_unit = 0;
    bool have_last = false;
    for (const EditBuffer* buf : buffers) {
        for (const EditBuffer::Run& run : buf->m_runs) {
            for (u32 i = run.first; i < run.first + run.count; ++i) {
                if (run.boxes) {
                    const BoxEdit& e = buf->m_boxes[i];
                    u64 covered = 0;
                    world.for_loaded(e.box, [&](ChunkHandle h, const Chunk&, const IBox& part) {
                        covered += static_cast<u64>(part.volume());
                        m_items.push_back(
                            {unit_of(world, h, e.channel, logs), e.value, local_box(part), false});
                    });
                    stats.not_loaded += static_cast<u64>(e.box.volume()) - covered;
                    continue;
                }
                const VoxelEdit& e = buf->m_points[i];
                const IVec3 c = VoxelWorld::chunk_of(e.pos);
                if (!have_last || !(c == last_chunk) || e.channel != last_channel) {
                    have_last = true;
                    last_chunk = c;
                    last_channel = e.channel;
                    last_handle = world.find_chunk(c);
                    last_unit = last_handle.valid() ? unit_of(world, last_handle, e.channel, logs) : 0;
                }
                if (!last_handle.valid()) {
                    ++stats.not_loaded;
                    continue;
                }
                m_items.push_back({last_unit, e.value, local_box(IBox::point(e.pos)), true});
            }
        }
    }

    // Stable counting sort by unit: the order of edits inside a chunk is kept.
    for (const Item& it : m_items) {
        ++m_units[it.unit].count;
    }
    u32 first = 0;
    for (Unit& u : m_units) {
        u.first = first;
        first += u.count;
        u.count = 0;
    }
    m_sorted.resize(m_items.size());
    for (const Item& it : m_items) {
        Unit& u = m_units[it.unit];
        m_sorted[u.first + u.count++] = it;
    }

    const auto run = [](u32 begin, u32 end, void* user) {
        auto* self = static_cast<EditApplier*>(user);
        for (u32 i = begin; i < end; ++i) {
            self->run_unit(self->m_units[i]);
        }
    };
    const u32 n = static_cast<u32>(m_units.size());
    if (pool && n > 1 && m_items.size() > 64) { // below that waking the workers costs more
        pool->parallel_for(n, 1, run, this);
    } else {
        run(0, n, this);
    }
    for (const Unit& u : m_units) {
        stats.changed += u.changed;
        if (u.changed != 0 && u.channel == kBlocks) {
            voxel::LocalBox b{31, 31, 31, 0, 0, 0}; // around all edits, also those that changed nothing
            for (u32 i = u.first; i < u.first + u.count; ++i) {
                const voxel::LocalBox& x = m_sorted[i].box;
                b = {std::min(b.x0, x.x0), std::min(b.y0, x.y0), std::min(b.z0, x.z0),
                     std::max(b.x1, x.x1), std::max(b.y1, x.y1), std::max(b.z1, x.z1)};
            }
            world.mark_changed(u.chunk->coord(), b);
        }
    }
    return stats;
}

} // namespace vf::world
