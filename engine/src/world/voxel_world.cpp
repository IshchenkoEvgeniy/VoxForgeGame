#include "world/voxel_world.h"

#include "core/assert.h"
#include "voxel/volume.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace vf::world {
namespace {

using voxel::kBrickMask;
using voxel::kBrickSize;

u32 index_of(IVec3 p) {
    return voxel::local_index(static_cast<u32>(p.x & kBrickMask), static_cast<u32>(p.y & kBrickMask),
                              static_cast<u32>(p.z & kBrickMask));
}

IBox chunk_box(IVec3 c) {
    const IVec3 origin{c.x * kBrickSize, c.y * kBrickSize, c.z * kBrickSize};
    return {origin, origin + IVec3{kBrickMask, kBrickMask, kBrickMask}};
}

// Calls fn(chunk coordinate, part of the box inside this chunk) in key order.
template <class F> void for_chunks(const IBox& box, F&& fn) {
    const IVec3 c0 = VoxelWorld::chunk_of(box.min), c1 = VoxelWorld::chunk_of(box.max);
    for (i32 y = c0.y; y <= c1.y; ++y) {
        for (i32 z = c0.z; z <= c1.z; ++z) {
            for (i32 x = c0.x; x <= c1.x; ++x) {
                fn(IVec3{x, y, z}, box.intersect(chunk_box({x, y, z})));
            }
        }
    }
}

u64 hash_name(std::string_view s) {
    u64 h = 0xCBF29CE484222325ull;
    for (const char c : s) {
        h = (h ^ static_cast<u8>(c)) * 0x100000001B3ull;
    }
    return h;
}

} // namespace

u32 Chunk::get(const ChannelRegistry& channels, ChannelId ch, u32 idx) const {
    const ChannelData* d = channel(ch);
    return d ? d->get(idx) : channels[ch].default_value;
}

ChannelData& Chunk::for_write(const ChannelRegistry& channels, ChannelId ch) {
    if (ch >= m_channels.size()) {
        m_channels.resize(ch + 1);
    }
    if (!m_channels[ch]) {
        m_channels[ch] = std::make_shared<ChannelData>(channels[ch]);
    } else if (m_channels[ch].use_count() > 1) {
        m_channels[ch] = std::make_shared<ChannelData>(*m_channels[ch]); // a save still reads the old one
    } else {
        std::atomic_thread_fence(std::memory_order_acquire); // pairs with the release by the save
    }
    return *m_channels[ch];
}

void Chunk::drop_if_default(ChannelId ch) {
    if (m_channels[ch]->is_default()) {
        m_channels[ch].reset();
    }
}

u32 Chunk::exchange(const ChannelRegistry& channels, ChannelId ch, u32 idx, u32 value) {
    VF_ASSERT(value <= channels[ch].max_value(), "value does not fit into the channel");
    if (!channel(ch) && value == channels[ch].default_value) {
        return value;
    }
    const u32 old = for_write(channels, ch).exchange(idx, value);
    if (old != value) {
        touched(channels, ch);
        if (value == channels[ch].default_value) {
            drop_if_default(ch);
        }
    }
    return old;
}

u32 Chunk::fill(const ChannelRegistry& channels, ChannelId ch, const voxel::LocalBox& box, u32 value) {
    VF_ASSERT(value <= channels[ch].max_value(), "value does not fit into the channel");
    if (!channel(ch) && value == channels[ch].default_value) {
        return 0;
    }
    const u32 changed = for_write(channels, ch).fill(box, value);
    if (changed > 0) {
        touched(channels, ch);
    }
    if (value == channels[ch].default_value) {
        drop_if_default(ch);
    }
    return changed;
}

u32 Chunk::count_equal(const ChannelRegistry& channels, ChannelId ch, const voxel::LocalBox& box,
                       u32 value) const {
    if (const ChannelData* d = channel(ch)) {
        return d->count_equal(box, value);
    }
    return value == channels[ch].default_value
               ? (box.x1 - box.x0 + 1u) * (box.y1 - box.y0 + 1u) * (box.z1 - box.z0 + 1u)
               : 0;
}

void Chunk::assign(const ChannelRegistry& channels, ChannelId ch, const u32* values) {
    for_write(channels, ch).assign(values);
    drop_if_default(ch);
}

usize Chunk::memory_bytes() const {
    usize n = sizeof(Chunk) + m_channels.capacity() * sizeof(m_channels[0]);
    for (const auto& c : m_channels) {
        n += c ? c->memory_bytes() : 0;
    }
    return n;
}

VoxelWorld::VoxelWorld(const ChannelRegistry& channels, WorldHeight height)
    : m_registry(channels), m_height(height) {
    VF_ASSERT((height.min_y & kBrickMask) == 0 && ((height.max_y + 1) & kBrickMask) == 0 &&
                  height.min_y < height.max_y,
              "world height must be whole chunks");
}

bool VoxelWorld::in_world(IVec3 p) const {
    return voxel::in_range(p) && p.y >= m_height.min_y && p.y <= m_height.max_y;
}

bool VoxelWorld::chunk_in_world(IVec3 c) const {
    // Compared in chunks: multiplying an arbitrary coordinate by 32 could overflow.
    constexpr i32 kLimit = voxel::kCoordLimit / kBrickSize;
    return c.x >= -kLimit && c.x < kLimit && c.z >= -kLimit && c.z < kLimit && c.y >= -kLimit &&
           c.y < kLimit && c.y >= (m_height.min_y >> voxel::kBrickShift) &&
           c.y <= (m_height.max_y >> voxel::kBrickShift);
}

ChunkHandle VoxelWorld::create_chunk(IVec3 c) {
    if (!chunk_in_world(c)) {
        return {};
    }
    (void)unpark_chunk(c); // what was there comes back
    const auto [it, inserted] = m_by_key.try_emplace(voxel::brick_key(c), 0u);
    if (inserted) {
        auto chunk = std::make_unique<Chunk>(c);
        chunk->set_unsaved(true); // a save remembers which chunks exist
        it->second = add_slot(std::move(chunk));
    }
    return {it->second, m_slots[it->second].generation};
}

void VoxelWorld::mark(IVec3 c, const voxel::LocalBox& b) {
    constexpr usize kMaxTracked = 1u << 16; // nobody has looked for a long time (minimised window)
    if (m_all_changed) {
        return;
    }
    ChunkChange& change =
        m_changed.try_emplace(voxel::brick_key(c), voxel::brick_key(c), 0u, 0u).first->second;
    const auto reached = [&](i32 margin) { // neighbours within `margin` voxels of the box
        const auto axis = [margin](u32 side, i32 lo, i32 hi) {
            return side == 1 || (side == 0 ? lo < margin : hi > kBrickMask - margin);
        };
        u32 mask = 0;
        for (u32 i = 0; i < 27; ++i) {
            mask |= u32{axis(i % 3, b.x0, b.x1) && axis(i / 9, b.y0, b.y1) && axis(i / 3 % 3, b.z0, b.z1)}
                    << i;
        }
        return mask;
    };
    change.near |= reached(1);
    change.lit |= reached(16); // the renderer also reads the light of two voxels around a chunk
    if (m_changed.size() > kMaxTracked) {
        m_changed.clear();
        m_all_changed = true;
    }
}

bool VoxelWorld::take_changes(std::vector<ChunkChange>* out) {
    out->clear();
    for (const auto& [key, change] : m_changed) {
        out->push_back(change);
    }
    std::sort(out->begin(), out->end(),
              [](const ChunkChange& a, const ChunkChange& b) { return a.key < b.key; });
    m_changed.clear();
    const bool all = !m_tracking || m_all_changed;
    m_tracking = true;
    m_all_changed = false;
    return all;
}

u32 VoxelWorld::add_slot(std::unique_ptr<Chunk> chunk) {
    constexpr usize kMaxArrivals = 1u << 16; // nobody looks (tools, tests)
    mark_changed(chunk->coord());
    if (m_arrivals.size() < kMaxArrivals) {
        m_arrivals.push_back(voxel::brick_key(chunk->coord()));
    } else {
        m_all_arrived = true;
    }
    u32 slot = static_cast<u32>(m_slots.size());
    if (m_free.empty()) {
        m_slots.emplace_back();
    } else {
        slot = m_free.back();
        m_free.pop_back();
    }
    m_slots[slot].chunk = std::move(chunk);
    return slot;
}

bool VoxelWorld::take_arrivals(std::vector<u64>* out) {
    out->clear();
    out->swap(m_arrivals);
    std::sort(out->begin(), out->end());
    out->erase(std::unique(out->begin(), out->end()), out->end());
    return std::exchange(m_all_arrived, false);
}

bool VoxelWorld::take_departures(std::vector<u64>* out) {
    out->clear();
    out->swap(m_departures);
    std::sort(out->begin(), out->end());
    out->erase(std::unique(out->begin(), out->end()), out->end());
    return std::exchange(m_all_departed, false);
}

void VoxelWorld::depart(u64 key) {
    if (m_departures.size() < 1u << 16) {
        m_departures.push_back(key);
    } else {
        m_all_departed = true;
    }
}

bool VoxelWorld::remove_chunk(ChunkHandle h) {
    const Chunk* c = resolve(h);
    if (!c) {
        return false;
    }
    mark_changed(c->coord());
    depart(voxel::brick_key(c->coord()));
    m_by_key.erase(voxel::brick_key(c->coord()));
    m_slots[h.slot].chunk.reset();
    release_slot(h.slot);
    return true;
}

void VoxelWorld::release_slot(u32 slot) {
    if (++m_slots[slot].generation != 0) { // a slot whose generations ran out is retired
        m_free.push_back(slot);
    }
}

void VoxelWorld::clear() {
    for (const ChunkHandle h : sorted_chunks()) {
        (void)remove_chunk(h);
    }
    m_parked.clear();
}

void VoxelWorld::park_chunk(ChunkHandle h) {
    if (!resolve(h)) {
        return;
    }
    std::unique_ptr<Chunk> c = std::move(m_slots[h.slot].chunk);
    const u64 key = voxel::brick_key(c->coord());
    mark_changed(c->coord());
    depart(key);
    m_by_key.erase(key);
    release_slot(h.slot);
    m_parked[key] = std::move(c);
}

bool VoxelWorld::unpark_chunk(IVec3 c) {
    if (m_parked.empty() || !chunk_in_world(c)) {
        return false;
    }
    auto node = m_parked.extract(voxel::brick_key(c));
    return !node.empty() && insert_chunk(std::move(node.mapped()));
}

usize VoxelWorld::parked_bytes() const {
    usize n = 0;
    for (const auto& [key, c] : m_parked) {
        n += c->memory_bytes();
    }
    return n;
}

std::vector<const Chunk*> VoxelWorld::all_chunks() const {
    std::vector<std::pair<u64, const Chunk*>> order;
    order.reserve(m_by_key.size() + m_parked.size());
    for (const auto& [key, slot] : m_by_key) {
        order.emplace_back(key, m_slots[slot].chunk.get());
    }
    for (const auto& [key, c] : m_parked) {
        order.emplace_back(key, c.get());
    }
    std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<const Chunk*> out;
    out.reserve(order.size());
    for (const auto& [key, c] : order) {
        out.push_back(c);
    }
    return out;
}

Chunk* VoxelWorld::find_any(IVec3 c) {
    if (Chunk* loaded = chunk_at(c)) {
        return loaded;
    }
    const auto it = chunk_in_world(c) ? m_parked.find(voxel::brick_key(c)) : m_parked.end();
    return it == m_parked.end() ? nullptr : it->second.get();
}

bool VoxelWorld::insert_chunk(std::unique_ptr<Chunk> chunk) {
    const IVec3 c = chunk->coord();
    if (!chunk_in_world(c) || find_chunk(c).valid() || m_parked.contains(voxel::brick_key(c))) {
        return false;
    }
    m_by_key.emplace(voxel::brick_key(c), add_slot(std::move(chunk)));
    return true;
}

ChunkHandle VoxelWorld::find_chunk(IVec3 c) const {
    constexpr i32 kLimit = voxel::kCoordLimit / kBrickSize;
    if (c.x < -kLimit || c.x >= kLimit || c.y < -kLimit || c.y >= kLimit || c.z < -kLimit || c.z >= kLimit) {
        return {}; // the key would wrap around to another chunk
    }
    const auto it = m_by_key.find(voxel::brick_key(c));
    return it == m_by_key.end() ? ChunkHandle{} : ChunkHandle{it->second, m_slots[it->second].generation};
}

const Chunk* VoxelWorld::resolve(ChunkHandle h) const {
    if (!h.valid() || h.slot >= m_slots.size() || m_slots[h.slot].generation != h.generation) {
        return nullptr;
    }
    return m_slots[h.slot].chunk.get();
}

Chunk* VoxelWorld::resolve(ChunkHandle h) {
    return const_cast<Chunk*>(static_cast<const VoxelWorld*>(this)->resolve(h));
}

const Chunk* VoxelWorld::chunk_at(IVec3 c) const {
    return resolve(find_chunk(c));
}

Chunk* VoxelWorld::chunk_at(IVec3 c) {
    return resolve(find_chunk(c));
}

std::vector<ChunkHandle> VoxelWorld::sorted_chunks() const {
    std::vector<std::pair<u64, u32>> order(m_by_key.begin(), m_by_key.end());
    std::sort(order.begin(), order.end());
    std::vector<ChunkHandle> out;
    out.reserve(order.size());
    for (const auto& [key, slot] : order) {
        out.push_back({slot, m_slots[slot].generation});
    }
    return out;
}

bool VoxelWorld::box_loaded(const IBox& box) const {
    if (box.empty()) {
        return true;
    }
    u64 covered = 0;
    for_loaded(box, [&](ChunkHandle, const Chunk&, const IBox& part) {
        covered += static_cast<u64>(part.volume());
    });
    return covered == static_cast<u64>(box.volume());
}

bool VoxelWorld::get(IVec3 p, ChannelId ch, u32* out) const {
    const Chunk* c = chunk_at(chunk_of(p));
    if (!c) {
        return false;
    }
    *out = c->get(m_registry, ch, index_of(p));
    return true;
}

bool VoxelWorld::set(IVec3 p, ChannelId ch, u32 value, u32* old) {
    Chunk* c = chunk_at(chunk_of(p));
    if (!c) {
        return false;
    }
    const u32 previous = c->exchange(m_registry, ch, index_of(p), value);
    if (old) {
        *old = previous;
    }
    if (ch == kBlocks && previous != value) {
        const u8 x = static_cast<u8>(p.x & kBrickMask), y = static_cast<u8>(p.y & kBrickMask),
                 z = static_cast<u8>(p.z & kBrickMask);
        mark_changed(c->coord(), {x, y, z, x, y, z});
    }
    return true;
}

bool VoxelWorld::read_box(const IBox& box, ChannelId ch, u32* out) const {
    if (box.empty()) {
        return true;
    }
    const usize row = static_cast<usize>(box.size().x);
    const usize layer = row * static_cast<usize>(box.size().z);
    const u32 def = m_registry[ch].default_value;
    bool loaded = true;
    for_chunks(box, [&](IVec3 cc, const IBox& part) {
        const Chunk* c = chunk_at(cc);
        loaded = loaded && c;
        const ChannelData* d = c ? c->channel(ch) : nullptr;
        for (i32 y = part.min.y; y <= part.max.y; ++y) {
            for (i32 z = part.min.z; z <= part.max.z; ++z) {
                u32* dst = out + static_cast<usize>(y - box.min.y) * layer +
                           static_cast<usize>(z - box.min.z) * row +
                           static_cast<usize>(part.min.x - box.min.x);
                const u32 n = static_cast<u32>(part.max.x - part.min.x + 1);
                if (d) {
                    d->read_row(index_of({part.min.x, y, z}), n, dst);
                } else {
                    std::fill(dst, dst + n, def);
                }
            }
        }
    });
    return loaded;
}

bool VoxelWorld::fill_box(const IBox& box, ChannelId ch, u32 value) {
    if (box.empty()) {
        return true;
    }
    bool loaded = true;
    for_chunks(box, [&](IVec3 cc, const IBox& part) {
        Chunk* c = chunk_at(cc);
        if (!c) {
            loaded = false;
            return;
        }
        const auto local = [](i32 v) { return static_cast<u8>(v & kBrickMask); };
        if (ch == kBlocks) {
            mark_changed(cc);
        }
        (void)c->fill(m_registry, ch,
                      {local(part.min.x), local(part.min.y), local(part.min.z), local(part.max.x),
                       local(part.max.y), local(part.max.z)},
                      value);
    });
    return loaded;
}

bool raycast(const VoxelWorld& world, const VoxelRegistry& registry, const f64 origin[3], const f64 dir[3],
             f64 max_distance, VoxelRayHit* hit) {
    const f64 len = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    if (!(len > 0)) {
        return false;
    }
    i32 cell[3], step[3];
    f64 t_max[3], t_delta[3];
    for (int a = 0; a < 3; ++a) {
        const f64 d = dir[a] / len, base = std::floor(origin[a]);
        cell[a] = static_cast<i32>(base);
        step[a] = d > 0 ? 1 : d < 0 ? -1 : 0;
        t_delta[a] = d != 0 ? std::fabs(1.0 / d) : std::numeric_limits<f64>::infinity();
        t_max[a] = d > 0   ? (base + 1.0 - origin[a]) / d
                   : d < 0 ? (base - origin[a]) / d
                           : std::numeric_limits<f64>::infinity();
    }
    IVec3 cached = VoxelWorld::chunk_of({cell[0], cell[1], cell[2]});
    const Chunk* chunk = world.resolve(world.find_chunk(cached));
    f64 t = 0;
    u32 face = 6;
    while (t <= max_distance) {
        const IVec3 p{cell[0], cell[1], cell[2]};
        if (const IVec3 c = VoxelWorld::chunk_of(p); !(c == cached)) {
            cached = c;
            chunk = world.resolve(world.find_chunk(c));
        }
        if (chunk) {
            const auto s = static_cast<VoxelState>(chunk->get(world.channels(), kBlocks, index_of(p)));
            if (s != kAir && !(registry.flags(s) & kVoxelFluid)) {
                *hit = {p, face, t, s};
                return true;
            }
        }
        const int a = t_max[0] <= t_max[1] ? (t_max[0] <= t_max[2] ? 0 : 2) : (t_max[1] <= t_max[2] ? 1 : 2);
        t = t_max[a];
        t_max[a] += t_delta[a];
        cell[a] += step[a];
        face = static_cast<u32>(a) * 2 + (step[a] > 0 ? 1u : 0u); // moving +X enters through -X
    }
    return false;
}

usize VoxelWorld::memory_bytes() const {
    usize n = m_slots.capacity() * sizeof(Slot);
    for (const Slot& s : m_slots) {
        n += s.chunk ? s.chunk->memory_bytes() : 0;
    }
    return n;
}

u64 VoxelWorld::hash(u64 seed, bool modified_only) const {
    // By channel name: registration order must not matter.
    std::vector<std::pair<std::string_view, ChannelId>> order;
    for (ChannelId ch = 0; ch < m_registry.count(); ++ch) {
        if (!m_registry[ch].derived) {
            order.emplace_back(m_registry[ch].name, ch);
        }
    }
    std::sort(order.begin(), order.end());
    std::vector<u16> scratch(voxel::kBrickVolume);
    u64 h = seed ^ 0x6A09E667F3BCC908ull;
    for (const Chunk* c : all_chunks()) {
        if (modified_only && !c->modified()) {
            continue;
        }
        for (const auto& [name, ch] : order) {
            const ChannelData* d = c->channel(ch);
            if (!d || d->is_default()) {
                continue;
            }
            h = (h ^ voxel::brick_key(c->coord())) * 0x100000001B3ull;
            h = (h ^ hash_name(name)) * 0x100000001B3ull;
            h = d->hash(h, scratch.data());
        }
    }
    return h;
}

} // namespace vf::world
