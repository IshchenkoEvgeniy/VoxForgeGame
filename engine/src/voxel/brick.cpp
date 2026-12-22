#include "voxel/brick.h"

#include "core/assert.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace vf::voxel {
namespace {

constexpr u32 kWordsPerBit = kBrickVolume / 64; // index words per bit of width

u8 log2_bits(u32 bits) {
    return bits == 1 ? 0 : bits == 2 ? 1 : bits == 4 ? 2 : 3;
}

u32 bits_for(usize distinct) {
    return distinct <= 2 ? 1 : distinct <= 4 ? 2 : distinct <= 16 ? 4 : 8;
}

u64 mix(u64 h, u64 v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    h ^= h >> 31;
    h *= 0xBF58476D1CE4E5B9ull;
    h ^= h >> 29;
    return h;
}

} // namespace

Brick::Brick(u16 value) {
    make_uniform(value);
}

void Brick::make_uniform(u16 value) {
    m_mode = Mode::Uniform;
    m_bits = 0;
    m_shift = 0;
    m_value = value;
    m_nonzero = value != 0 ? kBrickVolume : 0;
    m_words = {};
    m_palette = {};
    m_counts = {};
    m_raw = {};
}

u16 Brick::get(u32 idx) const {
    VF_ASSERT(idx < kBrickVolume, "brick index out of range");
    switch (m_mode) {
    case Mode::Uniform:
        return m_value;
    case Mode::Paletted:
        return m_palette[index_at(idx)];
    case Mode::Raw16:
        return m_raw[idx];
    }
    VF_UNREACHABLE();
}

void Brick::uniform_to_paletted() {
    m_mode = Mode::Paletted;
    m_bits = 1;
    m_shift = 0;
    m_words.assign(kWordsPerBit, 0);
    m_palette.assign(1, m_value);
    m_palette.reserve(2);
    m_counts.assign(1, static_cast<u16>(kBrickVolume)); // 32768 fits u16
    m_counts.reserve(2);
}

void Brick::grow() {
    VF_ASSERT(m_mode == Mode::Paletted, "grow of a non-paletted brick");
    if (m_bits == 8) {
        to_raw();
        return;
    }
    const u32 new_bits = m_bits * 2u;
    std::vector<u64> words(kWordsPerBit * new_bits, 0);
    const u8 new_shift = log2_bits(new_bits);
    for (u32 i = 0; i < kBrickVolume; ++i) {
        const u64 pi = index_at(i);
        const u32 bit = i << new_shift;
        words[bit >> 6] |= pi << (bit & 63);
    }
    m_words = std::move(words);
    m_bits = static_cast<u8>(new_bits);
    m_shift = new_shift;
    m_palette.reserve(usize{1} << new_bits);
    m_counts.reserve(usize{1} << new_bits);
}

void Brick::to_raw() {
    std::vector<u16> raw(kBrickVolume);
    decode(raw.data());
    m_mode = Mode::Raw16;
    m_bits = 0;
    m_shift = 0;
    m_raw = std::move(raw);
    m_words = {};
    m_palette = {};
    m_counts = {};
}

u32 Brick::slot_for(u16 value) {
    u32 free_slot = kRawSlot;
    for (u32 i = 0; i < m_palette.size(); ++i) {
        if (m_counts[i] > 0) {
            if (m_palette[i] == value) {
                return i;
            }
        } else if (free_slot == kRawSlot) {
            free_slot = i;
        }
    }
    if (free_slot != kRawSlot) {
        m_palette[free_slot] = value;
        return free_slot;
    }
    if (m_palette.size() >= (usize{1} << m_bits)) {
        grow();
        if (m_mode == Mode::Raw16) {
            return kRawSlot;
        }
    }
    m_palette.push_back(value);
    m_counts.push_back(0);
    return static_cast<u32>(m_palette.size() - 1);
}

u16 Brick::exchange(u32 idx, u16 value) {
    VF_ASSERT(idx < kBrickVolume, "brick index out of range");
    u16 old = 0;
    if (m_mode == Mode::Uniform) {
        if (value == m_value) {
            return value;
        }
        uniform_to_paletted();
    }
    if (m_mode == Mode::Paletted) {
        const u32 old_pi = index_at(idx);
        old = m_palette[old_pi];
        if (old == value) {
            return old;
        }
        const u32 pi = slot_for(value);
        if (pi != kRawSlot) {
            --m_counts[old_pi];
            ++m_counts[pi];
            set_index(idx, pi);
            m_nonzero = m_nonzero + (value != 0) - (old != 0);
            if (m_counts[pi] == kBrickVolume) {
                make_uniform(value);
            }
            return old;
        }
        // switched to raw16: fall through with the same (decoded) content
    }
    old = m_raw[idx];
    m_raw[idx] = value;
    m_nonzero = m_nonzero + (value != 0) - (old != 0);
    return old;
}

u32 Brick::fill(const LocalBox& b, u16 value) {
    VF_ASSERT(b.x1 < kBrickSize && b.y1 < kBrickSize && b.z1 < kBrickSize && b.x0 <= b.x1 && b.y0 <= b.y1 &&
                  b.z0 <= b.z1,
              "bad local box");
    if (b.full()) {
        u32 same = 0;
        if (m_mode == Mode::Uniform) {
            same = m_value == value ? kBrickVolume : 0;
        } else if (m_mode == Mode::Paletted) {
            for (u32 i = 0; i < m_palette.size(); ++i) {
                same += m_palette[i] == value ? m_counts[i] : 0u;
            }
        } else {
            same = static_cast<u32>(std::count(m_raw.begin(), m_raw.end(), value));
        }
        make_uniform(value);
        return kBrickVolume - same;
    }
    if (m_mode == Mode::Uniform) {
        if (value == m_value) {
            return 0;
        }
        uniform_to_paletted();
    }
    u32 changed = 0;
    u32 pi = kRawSlot;
    if (m_mode == Mode::Paletted) {
        pi = slot_for(value);
    }
    if (m_mode == Mode::Paletted) {
        // Whole index words at a time: rows are mostly runs of one value.
        const u64 index_mask = (u64{1} << m_bits) - 1;
        const u64 ones = ~u64{0} / index_mask; // an index times this repeats it over the word
        const u64 pattern = pi * ones;
        const auto replace = [&](u32 old, u32 n) {
            m_counts[old] = static_cast<u16>(m_counts[old] - n);
            m_counts[pi] = static_cast<u16>(m_counts[pi] + n);
            m_nonzero = m_nonzero + (value != 0 ? n : 0) - (m_palette[old] != 0 ? n : 0);
            changed += n;
        };
        for (u32 y = b.y0; y <= b.y1; ++y) {
            for (u32 z = b.z0; z <= b.z1; ++z) {
                u32 bit = local_index(b.x0, y, z) << m_shift;
                const u32 end = (local_index(b.x1, y, z) + 1) << m_shift;
                while (bit < end) {
                    const u32 lo = bit & 63, n = std::min(64 - lo, end - bit);
                    const u64 mask = (n == 64 ? ~u64{0} : (u64{1} << n) - 1) << lo;
                    u64& w = m_words[bit >> 6];
                    bit += n;
                    if (((w ^ pattern) & mask) == 0) {
                        continue;
                    }
                    const u64 first = (w >> lo) & index_mask;
                    if (((w ^ (first * ones)) & mask) == 0) {
                        replace(static_cast<u32>(first), n >> m_shift);
                    } else {
                        for (u32 at = lo; at < lo + n; at += m_bits) {
                            const u32 old = static_cast<u32>((w >> at) & index_mask);
                            if (old != pi) {
                                replace(old, 1);
                            }
                        }
                    }
                    w = (w & ~mask) | (pattern & mask);
                }
            }
        }
        if (m_counts[pi] == kBrickVolume) {
            make_uniform(value);
        }
        return changed;
    }
    for (u32 y = b.y0; y <= b.y1; ++y) {
        for (u32 z = b.z0; z <= b.z1; ++z) {
            u16* row = m_raw.data() + local_index(0, y, z);
            for (u32 x = b.x0; x <= b.x1; ++x) {
                m_nonzero = m_nonzero + (value != 0) - (row[x] != 0);
                changed += row[x] != value;
                row[x] = value;
            }
        }
    }
    return changed;
}

template <class T> void Brick::read_row_as(u32 idx, u32 count, T* out) const {
    VF_ASSERT((idx & 31u) + count <= 32, "a row must not leave the brick");
    switch (m_mode) {
    case Mode::Uniform:
        std::fill(out, out + count, T{m_value});
        return;
    case Mode::Paletted: {
        const u32 bits = m_bits, index_mask = (1u << bits) - 1;
        const u16* palette = m_palette.data();
        u32 bit = idx << m_shift;
        const u64* w = m_words.data() + (bit >> 6);
        for (u32 done = 0; done < count; ++w) {
            u64 word = *w >> (bit & 63);
            const u32 n = std::min((64 - (bit & 63)) >> m_shift, count - done);
            bit = 0; // the following words are read from their start
            for (u32 i = 0; i < n; ++i, word >>= bits) {
                out[done + i] = palette[static_cast<u32>(word) & index_mask];
            }
            done += n;
        }
        return;
    }
    case Mode::Raw16:
        std::copy_n(m_raw.data() + idx, count, out);
        return;
    }
}

void Brick::read_row(u32 idx, u32 count, u32* out) const {
    read_row_as(idx, count, out);
}

void Brick::read_row(u32 idx, u32 count, u16* out) const {
    read_row_as(idx, count, out);
}

void Brick::decode(u16* out) const {
    switch (m_mode) {
    case Mode::Uniform:
        std::fill(out, out + kBrickVolume, m_value);
        return;
    case Mode::Paletted:
        for (u32 i = 0; i < kBrickVolume; i += kBrickSize) {
            read_row_as(i, kBrickSize, out + i);
        }
        return;
    case Mode::Raw16:
        std::memcpy(out, m_raw.data(), kBrickVolume * sizeof(u16));
        return;
    }
}

void Brick::assign(const u16* values) {
    // Distinct values, sorted: a 64K-bit presence set keeps this O(n) without sorting the voxels.
    std::vector<u64> seen(65536 / 64, 0);
    u32 nonzero = 0;
    for (u32 i = 0; i < kBrickVolume; ++i) {
        seen[values[i] >> 6] |= u64{1} << (values[i] & 63);
        nonzero += values[i] != 0;
    }
    std::vector<u16> distinct;
    for (u32 w = 0; w < seen.size(); ++w) {
        for (u64 bits = seen[w]; bits != 0; bits &= bits - 1) {
            distinct.push_back(static_cast<u16>(w * 64 + static_cast<u32>(std::countr_zero(bits))));
            if (distinct.size() > 256) {
                break;
            }
        }
        if (distinct.size() > 256) {
            break;
        }
    }
    if (distinct.size() == 1) {
        make_uniform(distinct[0]);
        return;
    }
    if (distinct.size() > 256) {
        make_uniform(0);
        m_mode = Mode::Raw16;
        m_raw.assign(values, values + kBrickVolume);
        m_nonzero = nonzero;
        return;
    }
    make_uniform(0);
    m_mode = Mode::Paletted;
    m_bits = static_cast<u8>(bits_for(distinct.size()));
    m_shift = log2_bits(m_bits);
    m_words.assign(kWordsPerBit * m_bits, 0);
    m_palette = distinct;
    m_counts.assign(distinct.size(), 0);
    u32 pi = 0;
    for (u32 i = 0; i < kBrickVolume; ++i) {
        if (m_palette[pi] != values[i]) { // voxels come in runs
            pi = static_cast<u32>(std::lower_bound(m_palette.begin(), m_palette.end(), values[i]) -
                                  m_palette.begin());
        }
        ++m_counts[pi];
        const u32 bit = i << m_shift;
        m_words[bit >> 6] |= static_cast<u64>(pi) << (bit & 63);
    }
    m_nonzero = nonzero;
}

bool Brick::uniform_value(u16* value) const {
    switch (m_mode) {
    case Mode::Uniform:
        *value = m_value;
        return true;
    case Mode::Paletted:
        for (u32 i = 0; i < m_palette.size(); ++i) {
            if (m_counts[i] == kBrickVolume) {
                *value = m_palette[i];
                return true;
            }
        }
        return false;
    case Mode::Raw16:
        return false;
    }
    VF_UNREACHABLE();
}

bool Brick::same_content(const Brick& o) const {
    if (m_nonzero != o.m_nonzero) {
        return false;
    }
    u16 a = 0, b = 0;
    const bool ua = uniform_value(&a), ub = o.uniform_value(&b);
    if (ua && ub) {
        return a == b;
    }
    for (u32 i = 0; i < kBrickVolume; ++i) {
        if (get(i) != o.get(i)) {
            return false;
        }
    }
    return true;
}

u32 Brick::distinct_values() const {
    switch (m_mode) {
    case Mode::Uniform:
        return 1;
    case Mode::Paletted: {
        u32 n = 0;
        for (const u16 c : m_counts) {
            n += c > 0;
        }
        return n;
    }
    case Mode::Raw16: {
        std::vector<u64> seen(65536 / 64, 0);
        for (const u16 v : m_raw) {
            seen[v >> 6] |= u64{1} << (v & 63);
        }
        u32 n = 0;
        for (const u64 w : seen) {
            n += static_cast<u32>(std::popcount(w));
        }
        return n;
    }
    }
    VF_UNREACHABLE();
}

void Brick::compact() {
    if (m_mode == Mode::Uniform) {
        return;
    }
    std::vector<u16> values(kBrickVolume);
    decode(values.data());
    assign(values.data());
}

usize Brick::memory_bytes() const {
    return sizeof(Brick) + m_words.capacity() * sizeof(u64) + m_palette.capacity() * sizeof(u16) +
           m_counts.capacity() * sizeof(u16) + m_raw.capacity() * sizeof(u16);
}

u64 Brick::hash(u64 h, u16* scratch) const {
    u16 uniform = 0;
    if (uniform_value(&uniform)) {
        return mix(mix(h, 1), uniform);
    }
    decode(scratch);
    bool all_same = true;
    for (u32 i = 1; i < kBrickVolume && all_same; ++i) {
        all_same = scratch[i] == scratch[0];
    }
    if (all_same) { // a raw brick that is uniform in fact hashes like a uniform one
        return mix(mix(h, 1), scratch[0]);
    }
    h = mix(h, 2);
    for (u32 i = 0; i < kBrickVolume; i += 4) {
        u64 w;
        std::memcpy(&w, scratch + i, sizeof(w));
        h = mix(h, w);
    }
    return h;
}

} // namespace vf::voxel
