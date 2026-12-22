#include "world/voxel_world.h"

#include "core/assert.h"
#include "voxel/volume.h"

#include <algorithm>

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
        m_channels[ch] = std::make_unique<ChannelData>(channels[ch]);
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
    if (old != value && value == channels[ch].default_value) {
        drop_if_default(ch);
    }
    return old;
}

void Chunk::fill(const ChannelRegistry& channels, ChannelId ch, const voxel::LocalBox& box, u32 value) {
    VF_ASSERT(value <= channels[ch].max_value(), "value does not fit into the channel");
    if (!channel(ch) && value == channels[ch].default_value) {
        return;
    }
    for_write(channels, ch).fill(box, value);
    if (value == channels[ch].default_value) {
        drop_if_default(ch);
    }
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

ChunkHandle VoxelWorld::create_chunk(IVec3 c) {
    // Compared in chunks: multiplying an arbitrary coordinate by 32 could overflow.
    constexpr i32 kLimit = voxel::kCoordLimit / kBrickSize;
    if (c.x < -kLimit || c.x >= kLimit || c.z < -kLimit || c.z >= kLimit || c.y < -kLimit || c.y >= kLimit ||
        c.y < (m_height.min_y >> voxel::kBrickShift) || c.y > (m_height.max_y >> voxel::kBrickShift)) {
        return {};
    }
    const auto [it, inserted] = m_by_key.try_emplace(voxel::brick_key(c), 0u);
    if (inserted) {
        if (m_free.empty()) {
            it->second = static_cast<u32>(m_slots.size());
            m_slots.emplace_back();
        } else {
            it->second = m_free.back();
            m_free.pop_back();
        }
        Slot& s = m_slots[it->second];
        s.chunk = std::make_unique<Chunk>();
        s.chunk->m_coord = c;
    }
    return {it->second, m_slots[it->second].generation};
}

bool VoxelWorld::remove_chunk(ChunkHandle h) {
    const Chunk* c = resolve(h);
    if (!c) {
        return false;
    }
    m_by_key.erase(voxel::brick_key(c->coord()));
    Slot& s = m_slots[h.slot];
    s.chunk.reset();
    if (++s.generation != 0) { // a slot whose generations ran out is retired
        m_free.push_back(h.slot);
    }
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
                for (i32 x = part.min.x; x <= part.max.x; ++x) {
                    *dst++ = d ? d->get(index_of({x, y, z})) : def;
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
        c->fill(m_registry, ch,
                {local(part.min.x), local(part.min.y), local(part.min.z), local(part.max.x),
                 local(part.max.y), local(part.max.z)},
                value);
    });
    return loaded;
}

usize VoxelWorld::memory_bytes() const {
    usize n = m_slots.capacity() * sizeof(Slot);
    for (const Slot& s : m_slots) {
        n += s.chunk ? s.chunk->memory_bytes() : 0;
    }
    return n;
}

u64 VoxelWorld::hash(u64 seed) const {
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
    for (const ChunkHandle handle : sorted_chunks()) {
        const Chunk* c = resolve(handle);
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
