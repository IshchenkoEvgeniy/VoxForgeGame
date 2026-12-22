#pragma once

#include "core/types.h"
#include "voxel/brick.h"

#include <string>
#include <string_view>
#include <vector>

// Voxel channels (docs/architecture/04-voxel-world.md, "Хранение: каналы и палитры"): named
// per-voxel data that the engine stores without knowing its meaning.
namespace vf::world {

using ChannelId = u32;
constexpr ChannelId kBlocks = 0; // "core:blocks", always present
constexpr u32 kMaxChannels = 64;

enum class ChannelStorage : u8 {
    Paletted, // few distinct values, up to 16 bits
    Dense,    // 8, 16 or 32 bits per voxel once anything differs from the default
    Sparse,   // sorted (position, value) pairs: a few marked voxels per chunk
    Bitset,   // 1 bit
};

struct ChannelDesc {
    std::string name; // "mygame:designation"
    u32 bits = 16;
    ChannelStorage storage = ChannelStorage::Paletted;
    bool derived = false; // a cache: not saved, not hashed
    u32 default_value = 0;
    std::string doc;

    u32 max_value() const { return bits == 32 ? 0xFFFF'FFFFu : (1u << bits) - 1; }
};

class ChannelRegistry {
  public:
    ChannelRegistry(); // only core:blocks

    // Registering the same description again returns the same id (hot reload).
    [[nodiscard]] bool add(const ChannelDesc& desc, ChannelId* out, std::string* error);
    bool find(std::string_view name, ChannelId* out) const;
    u32 count() const { return static_cast<u32>(m_channels.size()); }
    const ChannelDesc& operator[](ChannelId id) const { return m_channels[id]; }

  private:
    std::vector<ChannelDesc> m_channels;
};

// Values of one channel in one chunk (kBrickVolume voxels, voxel::local_index order).
class ChannelData {
  public:
    explicit ChannelData(const ChannelDesc& desc);

    u32 get(u32 idx) const;
    // Writes one voxel, returns the previous value.
    u32 exchange(u32 idx, u32 value);
    u32 fill(const voxel::LocalBox& box, u32 value); // returns the number of changed voxels
    // Values of `count` voxels from `idx` on, inside one row along X.
    void read_row(u32 idx, u32 count, u32* out) const;
    u32 count_equal(const voxel::LocalBox& box, u32 value) const;
    // Replaces all values (voxel::local_index order) with the most compact storage.
    void assign(const u32* values);
    // The palette storage, or nullptr for dense and sparse channels.
    const voxel::Brick* brick() const {
        return m_storage == ChannelStorage::Paletted || m_storage == ChannelStorage::Bitset ? &m_brick
                                                                                            : nullptr;
    }
    // All voxels hold the default. Exact for every storage except a raw16 palette (see Brick).
    bool is_default() const;
    usize memory_bytes() const;
    // Depends only on the values, not on how they are stored. `scratch` holds kBrickVolume.
    u64 hash(u64 h, u16* scratch) const;

  private:
    struct Entry {
        u16 idx;
        u32 value;
    };
    usize lower_bound(u32 idx) const;

    ChannelStorage m_storage;
    u8 m_bytes = 0; // dense element size
    u32 m_default;
    u32 m_differs = 0;           // dense: voxels that differ from the default
    voxel::Brick m_brick;        // paletted, bitset
    std::vector<u8> m_dense;     // empty while everything is default
    std::vector<Entry> m_sparse; // sorted by idx, never holds the default
};

} // namespace vf::world
