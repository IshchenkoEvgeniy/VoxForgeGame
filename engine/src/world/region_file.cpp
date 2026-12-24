#include "world/region_file.h"

#include "core/bytes.h"
#include "core/compress.h"

#include <algorithm>
#include <array>
#include <format>
#include <unordered_map>

namespace vf::world {
namespace {

constexpr u32 kMagic = 0x47524656; // "VFRG"
constexpr usize kHeaderBytes = 6 * sizeof(u32);
constexpr usize kMaxTableBytes = usize{64} << 20;
constexpr usize kMaxChunkBytes = kMaxChannels * (usize{voxel::kBrickVolume} * 4 + 16) + 16;
constexpr u32 kAbsent = 0, kDefaultsOnly = 1;
constexpr u32 kNone = 0xFFFF'FFFFu;

enum Kind : u8 { kUniform = 0, kPalette = 1, kRaw = 2 };

struct SavedChannel {
    std::string name;
    u32 bits = 0;
};

struct Table {
    std::vector<std::string> states;
    std::vector<SavedChannel> channels;
    std::array<u32, kRegionChunks> sizes{};
    std::array<u64, kRegionChunks> lived{};
};

u32 local_chunk(IVec3 c) {
    constexpr i32 kMask = kRegionSize - 1;
    return static_cast<u32>((c.x & kMask) | (c.z & kMask) << kRegionShift |
                            (c.y & kMask) << (2 * kRegionShift));
}

void put_name(ByteWriter& w, std::string_view s) {
    w.put(static_cast<u16>(s.size()));
    w.bytes(s.data(), s.size());
}

std::string get_name(ByteReader& r) {
    std::string s(r.get<u16>(), '\0');
    if (!r.bytes(s.data(), s.size())) {
        s.clear();
    }
    return s;
}

// Header and table; `chunks` receives the data of each chunk (views into `data`).
bool read_table(std::string_view data, IVec3 region, Table* t,
                std::array<std::string_view, kRegionChunks>* chunks, std::string* error) {
    ByteReader r(data);
    if (r.get<u32>() != kMagic) {
        *error = "not a region file";
        return false;
    }
    const u32 version = r.get<u32>();
    if (version < 1 || version > kRegionVersion) {
        *error = std::format("region format {} (this engine reads 1..{})", version, kRegionVersion);
        return false;
    }
    const i32 x = r.get<i32>(), y = r.get<i32>(), z = r.get<i32>();
    const u32 table_size = r.get<u32>();
    if (!r.ok() || !(IVec3{x, y, z} == region) || table_size > r.remaining()) {
        *error = "damaged region header";
        return false;
    }
    std::string body;
    if (!compress::zstd_decompress(data.substr(kHeaderBytes, table_size), kMaxTableBytes, &body, error)) {
        return false;
    }
    ByteReader b(body);
    const u32 states = b.get<u32>();
    for (u32 i = 0; i < states && b.ok(); ++i) {
        t->states.push_back(get_name(b));
    }
    const u32 channels = b.get<u32>();
    for (u32 i = 0; i < channels && b.ok(); ++i) {
        SavedChannel c;
        c.name = get_name(b);
        c.bits = b.get<u8>();
        t->channels.push_back(std::move(c));
    }
    b.bytes(t->sizes.data(), sizeof(t->sizes));
    if (version >= 2) {
        b.bytes(t->lived.data(), sizeof(t->lived));
    }
    usize at = kHeaderBytes + table_size;
    for (u32 i = 0; i < kRegionChunks; ++i) {
        const usize n = t->sizes[i] > kDefaultsOnly ? t->sizes[i] : 0;
        if (!b.ok() || n > data.size() - at) {
            *error = "damaged or truncated region file";
            return false;
        }
        (*chunks)[i] = data.substr(at, n);
        at += n;
    }
    if (at != data.size()) {
        *error = "damaged region file: unexpected data at the end";
        return false;
    }
    return true;
}

void read_values(const ChannelData& d, u32* out) {
    for (u32 row = 0; row < voxel::kBrickVolume; row += 32) {
        d.read_row(row, 32, out + row);
    }
}

// Distinct values in order of appearance: equal contents give equal bytes, however they are stored.
class ValueEncoder {
  public:
    ValueEncoder() : m_slot(65536, 0) {}

    void encode(const u32* v, u32 bits, ByteWriter& w) {
        for (const u32 p : m_palette) { // forget the previous channel
            if (p < 65536) {
                m_slot[p] = 0;
            }
        }
        m_palette.clear();
        m_wide.clear();
        m_index.resize(voxel::kBrickVolume);
        u32 last = ~v[0], last_index = 0;
        bool fits = true;
        for (u32 i = 0; i < voxel::kBrickVolume; ++i) {
            if (v[i] != last) {
                last = v[i];
                u32& slot = last < 65536 ? m_slot[last] : m_wide[last];
                if (slot == 0) {
                    if (m_palette.size() == 256) {
                        fits = false;
                        break;
                    }
                    m_palette.push_back(last);
                    slot = static_cast<u32>(m_palette.size());
                }
                last_index = slot - 1;
            }
            m_index[i] = static_cast<u8>(last_index);
        }
        if (!fits) {
            w.put(static_cast<u8>(kRaw));
            for (u32 i = 0; i < voxel::kBrickVolume; ++i) {
                bits <= 16 ? w.put(static_cast<u16>(v[i])) : w.put(v[i]);
            }
            return;
        }
        if (m_palette.size() == 1) {
            w.put(static_cast<u8>(kUniform));
            w.put(m_palette[0]);
            return;
        }
        w.put(static_cast<u8>(kPalette));
        w.put(static_cast<u16>(m_palette.size()));
        w.bytes(m_palette.data(), m_palette.size() * sizeof(u32));
        const u32 width = m_palette.size() <= 2    ? 1
                          : m_palette.size() <= 4  ? 2
                          : m_palette.size() <= 16 ? 4
                                                   : 8;
        const u32 per_byte = 8 / width;
        u8 packed[voxel::kBrickVolume / 8];
        for (u32 i = 0, n = 0; i < voxel::kBrickVolume;) {
            u32 byte = 0;
            for (u32 k = 0; k < per_byte; ++k) {
                byte |= u32{m_index[i++]} << (k * width);
            }
            packed[n++] = static_cast<u8>(byte);
            if (n == sizeof(packed)) {
                w.bytes(packed, n);
                n = 0;
            }
        }
    }

  private:
    std::vector<u32> m_slot; // value -> palette index + 1
    std::unordered_map<u32, u32> m_wide;
    std::vector<u32> m_palette;
    std::vector<u8> m_index;
};

bool decode_values(ByteReader& r, u32 bits, u32* out) {
    switch (r.get<u8>()) {
    case kUniform:
        std::fill(out, out + voxel::kBrickVolume, r.get<u32>());
        return r.ok();
    case kPalette: {
        const u32 n = r.get<u16>();
        u32 palette[256];
        if (n < 2 || n > 256 || !r.bytes(palette, n * sizeof(u32))) {
            return false;
        }
        const u32 width = n <= 2 ? 1 : n <= 4 ? 2 : n <= 16 ? 4 : 8;
        const u32 per_byte = 8 / width;
        for (u32 i = 0; i < voxel::kBrickVolume;) {
            const u32 byte = r.get<u8>();
            for (u32 k = 0; k < per_byte; ++k) {
                const u32 index = byte >> (k * width) & ((1u << width) - 1);
                if (index >= n) {
                    return false;
                }
                out[i++] = palette[index];
            }
        }
        return r.ok();
    }
    case kRaw:
        for (u32 i = 0; i < voxel::kBrickVolume; ++i) {
            out[i] = bits <= 16 ? r.get<u16>() : r.get<u32>();
        }
        return r.ok();
    default:
        return false;
    }
}

} // namespace

bool encode_region(const EncodeContext& ctx, IVec3 region, std::span<const ChunkSnapshot* const> chunks,
                   std::string_view previous, std::string* out, u32* chunk_count, std::string* error) {
    Table table;
    std::array<std::string_view, kRegionChunks> blobs{};
    if (!previous.empty() && !read_table(previous, region, &table, &blobs, error)) {
        return false;
    }
    // Names already in the table keep their numbers, so copied chunks stay valid.
    std::unordered_map<std::string, u32> state_ids;
    for (u32 i = 0; i < table.states.size(); ++i) {
        state_ids.emplace(table.states[i], i);
    }
    std::vector<u32> saved_state(ctx.registry->state_count(), kNone);
    const auto state_id = [&](u32 s) {
        if (saved_state[s] == kNone) {
            const std::string name = ctx.registry->state_name(static_cast<VoxelState>(s));
            const auto [it, inserted] = state_ids.try_emplace(name, static_cast<u32>(table.states.size()));
            if (inserted) {
                table.states.push_back(name);
            }
            saved_state[s] = it->second;
        }
        return saved_state[s];
    };
    // A channel whose bits changed gets a new entry: the width decides how old chunks are read.
    std::vector<u32> saved_channel(ctx.channels.size(), kNone);
    const auto channel_id = [&](ChannelId ch) {
        if (saved_channel[ch] == kNone) {
            const ChannelDesc& d = ctx.channels[ch];
            const auto it =
                std::find_if(table.channels.begin(), table.channels.end(),
                             [&](const SavedChannel& c) { return c.name == d.name && c.bits == d.bits; });
            saved_channel[ch] = static_cast<u32>(it - table.channels.begin());
            if (it == table.channels.end()) {
                table.channels.push_back({d.name, d.bits});
            }
        }
        return saved_channel[ch];
    };

    std::vector<std::string> fresh(chunks.size());
    std::vector<u32> values(voxel::kBrickVolume);
    ValueEncoder encoder;
    for (usize i = 0; i < chunks.size(); ++i) {
        const ChunkSnapshot& c = *chunks[i];
        ByteWriter w;
        u16 count = 0;
        w.put(count);
        for (const auto& [ch, data] : c.channels) {
            if (data->is_default()) {
                continue;
            }
            read_values(*data, values.data());
            if (ch == kBlocks) {
                u32 last = kNone, mapped = 0;
                for (u32& v : values) {
                    if (v != last) {
                        last = v;
                        mapped = state_id(v);
                    }
                    v = mapped;
                }
            }
            w.put(static_cast<u16>(channel_id(ch)));
            encoder.encode(values.data(), ctx.channels[ch].bits, w);
            ++count;
        }
        const u32 at = local_chunk(c.coord);
        table.sizes[at] = kDefaultsOnly;
        table.lived[at] = c.lived;
        blobs[at] = {};
        if (count > 0) {
            std::memcpy(w.buffer().data(), &count, sizeof(count));
            fresh[i] = compress::zstd_compress(w.buffer(), compress::kLevelDefault);
            table.sizes[at] = static_cast<u32>(fresh[i].size());
            blobs[at] = fresh[i];
        }
    }

    ByteWriter t;
    t.put(static_cast<u32>(table.states.size()));
    for (const std::string& s : table.states) {
        put_name(t, s);
    }
    t.put(static_cast<u32>(table.channels.size()));
    for (const SavedChannel& c : table.channels) {
        put_name(t, c.name);
        t.put(static_cast<u8>(c.bits));
    }
    t.bytes(table.sizes.data(), sizeof(table.sizes));
    t.bytes(table.lived.data(), sizeof(table.lived));
    const std::string packed = compress::zstd_compress(t.buffer(), compress::kLevelDefault);
    ByteWriter f;
    f.put(kMagic);
    f.put(kRegionVersion);
    f.put(region.x);
    f.put(region.y);
    f.put(region.z);
    f.put(static_cast<u32>(packed.size()));
    f.bytes(packed.data(), packed.size());
    *chunk_count = 0;
    for (u32 i = 0; i < kRegionChunks; ++i) {
        *chunk_count += table.sizes[i] != kAbsent;
        f.bytes(blobs[i].data(), blobs[i].size());
    }
    *out = f.take();
    return true;
}

bool decode_region(const DecodeContext& ctx, IVec3 region, std::string_view data, DecodedRegion* out,
                   std::string* error) {
    Table table;
    std::array<std::string_view, kRegionChunks> blobs{};
    if (!read_table(data, region, &table, &blobs, error)) {
        return false;
    }
    const ChannelRegistry& channels = *ctx.channels;
    std::vector<u32> states(table.states.size(), kNone);
    std::vector<bool> reported(table.states.size() + table.channels.size());
    std::vector<bool> other(table.states.size()); // the type has other properties now
    for (usize i = 0; i < states.size(); ++i) {
        VoxelState s = kAir;
        bool exact = false;
        if (ctx.registry->find_saved_state(table.states[i], &s, &exact)) {
            states[i] = s;
            other[i] = !exact;
        }
    }
    const auto missing = [&](usize slot, const std::string& what) {
        if (!reported[slot]) {
            reported[slot] = true;
            out->missing.push_back(what);
        }
    };

    std::vector<u32> values(voxel::kBrickVolume);
    std::string body;
    for (u32 i = 0; i < kRegionChunks; ++i) {
        if (table.sizes[i] == kAbsent) {
            continue;
        }
        constexpr u32 kMask = kRegionSize - 1;
        const IVec3 coord{region.x * kRegionSize + static_cast<i32>(i & kMask),
                          region.y * kRegionSize + static_cast<i32>(i >> (2 * kRegionShift)),
                          region.z * kRegionSize + static_cast<i32>(i >> kRegionShift & kMask)};
        auto chunk = std::make_unique<Chunk>(coord);
        chunk->set_modified(); // saves hold only modified chunks
        chunk->set_lived(table.lived[i]);
        const auto damaged = [&](std::string_view what) {
            *error = std::format("chunk ({}, {}, {}): {}", coord.x, coord.y, coord.z, what);
            return false;
        };
        if (table.sizes[i] > kDefaultsOnly) {
            std::string why;
            if (!compress::zstd_decompress(blobs[i], kMaxChunkBytes, &body, &why)) {
                return damaged(why);
            }
            ByteReader r(body);
            for (u32 left = r.get<u16>(); left > 0; --left) {
                const u32 index = r.get<u16>();
                if (!r.ok() || index >= table.channels.size() ||
                    !decode_values(r, table.channels[index].bits, values.data())) {
                    return damaged("damaged channel data");
                }
                const SavedChannel& saved = table.channels[index];
                ChannelId ch = 0;
                if (!channels.find(saved.name, &ch) || channels[ch].derived) {
                    missing(states.size() + index, "channel " + saved.name);
                    continue;
                }
                if (ch == kBlocks) {
                    u32 last = kNone, mapped = kAir;
                    for (u32& v : values) {
                        if (v != last) {
                            last = v;
                            if (v >= states.size()) {
                                return damaged("unknown voxel state number");
                            }
                            mapped = states[v];
                            if (mapped == kNone) {
                                if (!reported[v]) {
                                    out->lost.push_back(table.states[v]);
                                }
                                missing(v, table.states[v]);
                                mapped = kAir;
                            } else if (other[v] && !reported[v]) {
                                reported[v] = true;
                                out->lost.push_back(table.states[v]);
                            }
                        }
                        v = mapped;
                    }
                } else if (*std::max_element(values.begin(), values.end()) > channels[ch].max_value()) {
                    return damaged(std::format("values of channel '{}' do not fit into its {} bits now",
                                               saved.name, channels[ch].bits));
                }
                chunk->assign(channels, ch, values.data());
            }
            if (!r.ok() || r.remaining() != 0) {
                return damaged("damaged chunk data");
            }
        }
        out->chunks.push_back(std::move(chunk));
    }
    return true;
}

} // namespace vf::world
