#pragma once

#include "core/math.h"
#include "core/types.h"

#include <vector>

// Paletted 32³ brick of u16 voxel values (0 = empty). Shared by model volumes (editor, phase 3)
// and world chunks (phase 4). docs/architecture/04-voxel-world.md, "Палитровое хранилище".
namespace vf::voxel {

constexpr u32 kBrickShift = 5;
constexpr i32 kBrickSize = 1 << kBrickShift; // VF_CHUNK_SIZE: a compile-time constant (ADR-005)
constexpr i32 kBrickMask = kBrickSize - 1;
constexpr u32 kBrickVolume = 1u << (3 * kBrickShift);

// The only place that fixes the voxel order inside a brick: X fastest, then Z, then Y (Y-major:
// columns along Y are often uniform and compress well).
constexpr u32 local_index(u32 x, u32 y, u32 z) {
    return x | (z << kBrickShift) | (y << (2 * kBrickShift));
}

// Inclusive local box inside one brick, coordinates 0..31.
struct LocalBox {
    u8 x0, y0, z0, x1, y1, z1;
    bool full() const { return x0 == 0 && y0 == 0 && z0 == 0 && x1 == 31 && y1 == 31 && z1 == 31; }
};

class Brick {
  public:
    enum class Mode : u8 { Uniform, Paletted, Raw16 };

    Brick() = default; // uniform 0 (empty): no storage
    explicit Brick(u16 value);

    Mode mode() const { return m_mode; }
    // Index width: 0 (uniform), 1/2/4/8 (paletted), 16 (raw). Never 3, 5, 6 or 7: an index must not
    // cross a word boundary.
    u32 bits() const { return m_mode == Mode::Uniform ? 0 : m_mode == Mode::Raw16 ? 16 : m_bits; }

    u16 get(u32 idx) const;
    // Writes one voxel, returns the previous value. May grow the index width (1→2→4→8→raw).
    u16 exchange(u32 idx, u16 value);
    void set(u32 idx, u16 value) { (void)exchange(idx, value); }
    // Fills an inclusive local box, returns the number of changed voxels. A full box makes the brick
    // uniform without storage.
    u32 fill(const LocalBox& box, u16 value);
    // Values of `count` voxels from `idx` on, inside one row along X.
    void read_row(u32 idx, u32 count, u32* out) const;
    void read_row(u32 idx, u32 count, u16* out) const;

    // All 32768 values in local_index order.
    void decode(u16* out) const;
    // Replaces the content by `values` (local_index order) in canonical form (see compact).
    void assign(const u16* values);

    u32 count_nonzero() const { return m_nonzero; }
    bool empty() const { return m_nonzero == 0; }
    // True if all voxels are equal (`*value` receives it). Exact for uniform and paletted bricks
    // (a paletted brick becomes uniform as soon as one entry covers it); raw bricks report false
    // until compact.
    bool uniform_value(u16* value) const;
    // Same voxels, whatever the storage of either brick.
    bool same_content(const Brick& o) const;
    // Same storage byte for byte: a quick test that may miss equal bricks stored differently.
    bool same_storage(const Brick& o) const {
        return m_mode == o.m_mode && m_bits == o.m_bits && m_value == o.m_value && m_nonzero == o.m_nonzero &&
               m_palette == o.m_palette && m_words == o.m_words && m_raw == o.m_raw;
    }
    // Distinct values present (uniform 1, paletted live entries, raw: computed).
    u32 distinct_values() const;

    // Canonical form: uniform if one value, else the narrowest index width with the palette of live
    // values sorted ascending; raw only above 256 values. Equal content gives equal storage, so saved
    // files are byte-identical. Lazy: done on save or on demand, not on every write.
    void compact();

    usize memory_bytes() const;
    // Content hash, independent of storage mode and palette order. `scratch` holds kBrickVolume.
    u64 hash(u64 h, u16* scratch) const;

    // Read-only view of the storage for serialization: palette (paletted), packed index words
    // (paletted) or raw values (raw16).
    const std::vector<u16>& palette() const { return m_palette; }
    const std::vector<u64>& words() const { return m_words; }
    const std::vector<u16>& raw() const { return m_raw; }

  private:
    template <class T> void read_row_as(u32 idx, u32 count, T* out) const;
    u32 index_at(u32 idx) const {
        const u32 bit = idx << m_shift;
        return static_cast<u32>(m_words[bit >> 6] >> (bit & 63)) & ((1u << m_bits) - 1);
    }
    void set_index(u32 idx, u32 pi) {
        const u32 bit = idx << m_shift;
        const u64 mask = ((u64{1} << m_bits) - 1) << (bit & 63);
        u64& w = m_words[bit >> 6];
        w = (w & ~mask) | (static_cast<u64>(pi) << (bit & 63));
    }
    void uniform_to_paletted();
    // Palette slot for `value` in a paletted brick: an existing live entry, a free slot, a new entry,
    // or after growing the index width. Returns kRawSlot if the brick switched to raw16.
    u32 slot_for(u16 value);
    void grow();
    void to_raw();
    void make_uniform(u16 value);

    static constexpr u32 kRawSlot = 0xFFFF'FFFFu;

    Mode m_mode = Mode::Uniform;
    u8 m_bits = 0;   // paletted index width
    u8 m_shift = 0;  // log2(m_bits)
    u16 m_value = 0; // uniform value
    u32 m_nonzero = 0;
    std::vector<u64> m_words;   // paletted indices, 512 * bits words
    std::vector<u16> m_palette; // paletted: slot -> value (entries with count 0 are free)
    std::vector<u16> m_counts;  // paletted: slot -> number of voxels (≤ 32768)
    std::vector<u16> m_raw;     // raw16 values
};

} // namespace vf::voxel
