#include "world/channel.h"

#include "core/assert.h"
#include "world/voxel_registry.h"

#include <algorithm>
#include <cstring>
#include <format>

namespace vf::world {
namespace {

constexpr u64 kHashPrime = 0x100000001B3ull;

template <class F> void for_box(const voxel::LocalBox& b, F&& fn) {
    for (u32 y = b.y0; y <= b.y1; ++y) {
        for (u32 z = b.z0; z <= b.z1; ++z) {
            for (u32 x = b.x0; x <= b.x1; ++x) {
                fn(voxel::local_index(x, y, z));
            }
        }
    }
}

} // namespace

ChannelRegistry::ChannelRegistry() {
    ChannelDesc blocks;
    blocks.name = "core:blocks";
    blocks.doc = "Voxel states.";
    m_channels.push_back(std::move(blocks));
}

bool ChannelRegistry::add(const ChannelDesc& d, ChannelId* out, std::string* error) {
    const usize colon = d.name.find(':');
    if (colon == std::string::npos || !is_voxel_identifier(std::string_view(d.name).substr(0, colon)) ||
        !is_voxel_identifier(std::string_view(d.name).substr(colon + 1))) {
        *error = std::format("channel '{}': the name must look like mygame:designation", d.name);
        return false;
    }
    const bool dense_bits = d.bits == 8 || d.bits == 16 || d.bits == 32;
    const bool small_bits = d.bits == 1 || d.bits == 2 || d.bits == 4;
    if (!dense_bits && !small_bits) {
        *error = std::format("channel '{}': element bits must be 1, 2, 4, 8, 16 or 32", d.name);
        return false;
    }
    if (d.storage == ChannelStorage::Paletted && d.bits == 32) {
        *error =
            std::format("channel '{}': paletted storage holds up to 16 bits, use dense or sparse", d.name);
        return false;
    }
    if (d.storage == ChannelStorage::Dense && !dense_bits) {
        *error = std::format("channel '{}': dense storage needs 8, 16 or 32 bits, use paletted", d.name);
        return false;
    }
    if (d.storage == ChannelStorage::Bitset && d.bits != 1) {
        *error = std::format("channel '{}': bitset storage needs 1 bit", d.name);
        return false;
    }
    if (d.default_value > d.max_value()) {
        *error = std::format("channel '{}': default {} does not fit into {} bits", d.name, d.default_value,
                             d.bits);
        return false;
    }
    ChannelId id = 0;
    if (find(d.name, &id)) {
        const ChannelDesc& old = m_channels[id];
        if (old.bits != d.bits || old.storage != d.storage || old.derived != d.derived ||
            old.default_value != d.default_value) {
            *error = std::format("channel '{}' is already registered with another layout", d.name);
            return false;
        }
        m_channels[id].doc = d.doc;
        *out = id;
        return true;
    }
    if (m_channels.size() >= kMaxChannels) {
        *error = std::format("channel '{}': the limit of {} channels is reached", d.name, kMaxChannels);
        return false;
    }
    *out = count();
    m_channels.push_back(d);
    return true;
}

bool ChannelRegistry::find(std::string_view name, ChannelId* out) const {
    for (ChannelId i = 0; i < count(); ++i) {
        if (m_channels[i].name == name) {
            *out = i;
            return true;
        }
    }
    return false;
}

ChannelData::ChannelData(const ChannelDesc& desc)
    : m_storage(desc.storage), m_bytes(static_cast<u8>(desc.bits / 8)), m_default(desc.default_value) {
    if (m_storage == ChannelStorage::Paletted || m_storage == ChannelStorage::Bitset) {
        m_brick = voxel::Brick(static_cast<u16>(m_default));
    }
}

usize ChannelData::lower_bound(u32 idx) const {
    return static_cast<usize>(std::lower_bound(m_sparse.begin(), m_sparse.end(), idx,
                                               [](const Entry& e, u32 i) { return e.idx < i; }) -
                              m_sparse.begin());
}

u32 ChannelData::get(u32 idx) const {
    switch (m_storage) {
    case ChannelStorage::Dense: {
        if (m_dense.empty()) {
            return m_default;
        }
        u32 v = 0; // little-endian (x64 only, ADR-011)
        std::memcpy(&v, m_dense.data() + usize{idx} * m_bytes, m_bytes);
        return v;
    }
    case ChannelStorage::Sparse: {
        const usize i = lower_bound(idx);
        return i < m_sparse.size() && m_sparse[i].idx == idx ? m_sparse[i].value : m_default;
    }
    case ChannelStorage::Paletted:
    case ChannelStorage::Bitset:
        break;
    }
    return m_brick.get(idx);
}

u32 ChannelData::exchange(u32 idx, u32 value) {
    switch (m_storage) {
    case ChannelStorage::Dense: {
        const u32 old = get(idx);
        if (old == value) {
            return old;
        }
        if (m_dense.empty()) {
            m_dense.resize(usize{voxel::kBrickVolume} * m_bytes);
            for (u32 i = 0; i < voxel::kBrickVolume; ++i) {
                std::memcpy(m_dense.data() + usize{i} * m_bytes, &m_default, m_bytes);
            }
        }
        std::memcpy(m_dense.data() + usize{idx} * m_bytes, &value, m_bytes);
        m_differs += (value != m_default ? 1u : 0u);
        m_differs -= (old != m_default ? 1u : 0u);
        return old;
    }
    case ChannelStorage::Sparse: {
        const usize i = lower_bound(idx);
        const auto at = m_sparse.begin() + static_cast<std::ptrdiff_t>(i);
        if (i < m_sparse.size() && at->idx == idx) {
            const u32 old = at->value;
            if (value == m_default) {
                m_sparse.erase(at);
            } else {
                at->value = value;
            }
            return old;
        }
        if (value != m_default) {
            m_sparse.insert(at, Entry{static_cast<u16>(idx), value});
        }
        return m_default;
    }
    case ChannelStorage::Paletted:
    case ChannelStorage::Bitset:
        break;
    }
    return m_brick.exchange(idx, static_cast<u16>(value));
}

void ChannelData::read_row(u32 idx, u32 count, u32* out) const {
    if (brick()) {
        m_brick.read_row(idx, count, out);
        return;
    }
    if (m_storage == ChannelStorage::Sparse) {
        std::fill(out, out + count, m_default);
        for (usize i = lower_bound(idx); i < m_sparse.size() && m_sparse[i].idx < idx + count; ++i) {
            out[m_sparse[i].idx - idx] = m_sparse[i].value;
        }
        return;
    }
    for (u32 i = 0; i < count; ++i) {
        out[i] = get(idx + i);
    }
}

u32 ChannelData::fill(const voxel::LocalBox& box, u32 value) {
    u32 changed = 0;
    switch (m_storage) {
    case ChannelStorage::Dense:
        if (box.full() && value == m_default) {
            changed = m_differs;
            m_dense = {};
            m_differs = 0;
            return changed;
        }
        for_box(box, [&](u32 idx) { changed += exchange(idx, value) != value; });
        return changed;
    case ChannelStorage::Sparse: {
        // One merge instead of an insertion per voxel (each would shift the tail).
        std::vector<Entry> next;
        const u32 volume = (box.x1 - box.x0 + 1u) * (box.y1 - box.y0 + 1u) * (box.z1 - box.z0 + 1u);
        u32 listed = 0, same = 0; // entries inside the box, those that already hold the value
        for (const Entry& e : m_sparse) {
            const u32 x = e.idx & 31u, z = (e.idx >> 5) & 31u, y = e.idx >> 10;
            const bool inside =
                x >= box.x0 && x <= box.x1 && y >= box.y0 && y <= box.y1 && z >= box.z0 && z <= box.z1;
            if (!inside) {
                next.push_back(e);
            } else {
                ++listed;
                same += e.value == value;
            }
        }
        if (value != m_default) {
            const std::ptrdiff_t kept = static_cast<std::ptrdiff_t>(next.size());
            for_box(box, [&](u32 idx) { next.push_back({static_cast<u16>(idx), value}); });
            std::inplace_merge(next.begin(), next.begin() + kept, next.end(),
                               [](const Entry& a, const Entry& b) { return a.idx < b.idx; });
        }
        m_sparse = std::move(next);
        return value == m_default ? listed : volume - same;
    }
    case ChannelStorage::Paletted:
    case ChannelStorage::Bitset:
        break;
    }
    return m_brick.fill(box, static_cast<u16>(value));
}

u32 ChannelData::count_equal(const voxel::LocalBox& box, u32 value) const {
    u16 uniform = 0;
    if (brick() && m_brick.uniform_value(&uniform)) {
        return uniform == value ? (box.x1 - box.x0 + 1u) * (box.y1 - box.y0 + 1u) * (box.z1 - box.z0 + 1u)
                                : 0;
    }
    u32 n = 0;
    for_box(box, [&](u32 idx) { n += get(idx) == value; });
    return n;
}

void ChannelData::assign(const u32* values) {
    if (brick()) {
        std::vector<u16> narrow(voxel::kBrickVolume);
        for (u32 i = 0; i < voxel::kBrickVolume; ++i) {
            narrow[i] = static_cast<u16>(values[i]);
        }
        m_brick.assign(narrow.data());
        return;
    }
    m_dense.clear();
    m_sparse.clear();
    m_differs = 0;
    for (u32 i = 0; i < voxel::kBrickVolume; ++i) {
        if (values[i] != m_default) {
            if (m_storage == ChannelStorage::Sparse) {
                m_sparse.push_back({static_cast<u16>(i), values[i]});
            } else {
                (void)exchange(i, values[i]);
            }
        }
    }
}

bool ChannelData::is_default() const {
    switch (m_storage) {
    case ChannelStorage::Dense:
        return m_differs == 0;
    case ChannelStorage::Sparse:
        return m_sparse.empty();
    case ChannelStorage::Paletted:
    case ChannelStorage::Bitset:
        break;
    }
    u16 v = 0;
    return m_brick.uniform_value(&v) && v == m_default;
}

usize ChannelData::memory_bytes() const {
    return sizeof(ChannelData) - sizeof(voxel::Brick) + m_brick.memory_bytes() + m_dense.capacity() +
           m_sparse.capacity() * sizeof(Entry);
}

u64 ChannelData::hash(u64 h, u16* scratch) const {
    if (m_storage == ChannelStorage::Paletted || m_storage == ChannelStorage::Bitset) {
        return m_brick.hash(h, scratch);
    }
    const auto mix = [&h](u32 idx, u32 value) {
        h = (h ^ idx) * kHashPrime;
        h = (h ^ value) * kHashPrime;
    };
    if (m_storage == ChannelStorage::Sparse) {
        for (const Entry& e : m_sparse) {
            mix(e.idx, e.value);
        }
        return h;
    }
    for (u32 i = 0; m_differs != 0 && i < voxel::kBrickVolume; ++i) {
        const u32 v = get(i);
        if (v != m_default) {
            mix(i, v);
        }
    }
    return h;
}

} // namespace vf::world
