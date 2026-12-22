#include "render/gif.h"

#include <algorithm>
#include <array>

namespace vf::render {
namespace {

constexpr u32 kBins = 1u << 18; // colours by their upper 6 bits per channel
constexpr u32 kColors = 255;    // the last index means "transparent"

u32 bin_of(const u8* p) {
    return u32{p[0]} >> 2 | u32{p[1]} >> 2 << 6 | u32{p[2]} >> 2 << 12;
}

struct Bin {
    u32 index = 0;
    u64 count = 0;
    std::array<u8, 3> rgb{};
};
struct Range {
    usize begin = 0, end = 0;
    u64 count = 0;
    usize axis = 0;
    u32 width = 0; // colour range along the axis
};

Range make_range(const std::vector<Bin>& bins, usize begin, usize end) {
    Range r{begin, end};
    std::array<u8, 3> lo{255, 255, 255}, hi{0, 0, 0};
    for (usize i = begin; i < end; ++i) {
        r.count += bins[i].count;
        for (usize c = 0; c < 3; ++c) {
            lo[c] = std::min(lo[c], bins[i].rgb[c]);
            hi[c] = std::max(hi[c], bins[i].rgb[c]);
        }
    }
    for (usize c = 0; c < 3; ++c) {
        const u32 w = begin < end ? static_cast<u32>(hi[c] - lo[c]) : 0u;
        if (w > r.width) {
            r.width = w;
            r.axis = c;
        }
    }
    return r;
}

// Median cut over all frames. map: colour bin -> palette index.
void build_palette(const std::vector<GifFrame>& frames, std::vector<u8>* palette, std::vector<u8>* map) {
    struct Sum {
        u64 n = 0, c[3] = {};
    };
    std::vector<Sum> sums(kBins);
    for (const GifFrame& f : frames) {
        for (usize i = 0; i + 3 < f.rgba.size(); i += 4) {
            Sum& s = sums[bin_of(f.rgba.data() + i)];
            ++s.n;
            for (usize c = 0; c < 3; ++c) {
                s.c[c] += f.rgba[i + c];
            }
        }
    }
    std::vector<Bin> bins;
    for (u32 i = 0; i < kBins; ++i) {
        if (const Sum& s = sums[i]; s.n != 0) {
            bins.push_back({i,
                            s.n,
                            {static_cast<u8>(s.c[0] / s.n), static_cast<u8>(s.c[1] / s.n),
                             static_cast<u8>(s.c[2] / s.n)}});
        }
    }
    std::vector<Range> ranges{make_range(bins, 0, bins.size())};
    while (ranges.size() < kColors) {
        usize best = ranges.size();
        f64 best_score = 0;
        for (usize i = 0; i < ranges.size(); ++i) {
            // Rare but distant colours count as well: a few glowing voxels keep their colour.
            const f64 w = ranges[i].width;
            const f64 score = ranges[i].end - ranges[i].begin < 2
                                  ? 0.0
                                  : w * w * std::min(static_cast<f64>(ranges[i].count), 4096.0);
            if (score > best_score) {
                best_score = score;
                best = i;
            }
        }
        if (best == ranges.size()) {
            break;
        }
        const Range r = ranges[best];
        std::sort(bins.begin() + static_cast<std::ptrdiff_t>(r.begin),
                  bins.begin() + static_cast<std::ptrdiff_t>(r.end), [&](const Bin& a, const Bin& b) {
                      return a.rgb[r.axis] != b.rgb[r.axis] ? a.rgb[r.axis] < b.rgb[r.axis]
                                                            : a.index < b.index;
                  });
        // Half way along the colour range: both sides are never empty.
        const u32 cut = (u32{bins[r.begin].rgb[r.axis]} + bins[r.end - 1].rgb[r.axis]) / 2;
        usize mid = r.begin;
        while (bins[mid].rgb[r.axis] <= cut) {
            ++mid;
        }
        ranges[best] = make_range(bins, r.begin, mid);
        ranges.push_back(make_range(bins, mid, r.end));
    }
    palette->assign(256 * 3, 0);
    map->assign(kBins, 0);
    for (usize i = 0; i < ranges.size(); ++i) {
        u64 n = 0, sum[3] = {};
        for (usize k = ranges[i].begin; k < ranges[i].end; ++k) {
            (*map)[bins[k].index] = static_cast<u8>(i);
            n += bins[k].count;
            for (usize c = 0; c < 3; ++c) {
                sum[c] += bins[k].count * bins[k].rgb[c];
            }
        }
        for (usize c = 0; c < 3 && n != 0; ++c) {
            (*palette)[i * 3 + c] = static_cast<u8>((sum[c] + n / 2) / n);
        }
    }
}

void put16(std::string* out, u32 v) {
    out->push_back(static_cast<char>(v & 255));
    out->push_back(static_cast<char>(v >> 8 & 255));
}

// LZW with 8-bit symbols, in sub-blocks of 255 bytes.
void put_lzw(std::string* out, const std::vector<u8>& data) {
    constexpr u32 kClear = 256, kEnd = 257, kTable = 1u << 14;
    std::vector<u32> keys(kTable), codes(kTable); // open addressing; key 0: free
    std::string bytes;
    u32 bits = 0, bit_count = 0, size = 9, next = 258;
    auto emit = [&](u32 code) {
        bits |= code << bit_count;
        bit_count += size;
        while (bit_count >= 8) {
            bytes.push_back(static_cast<char>(bits & 255));
            bits >>= 8;
            bit_count -= 8;
        }
    };
    emit(kClear);
    u32 prefix = data[0];
    for (usize i = 1; i < data.size(); ++i) {
        const u32 key = (prefix << 8 | data[i]) + 1;
        u32 slot = key * 2654435761u >> 18;
        while (keys[slot] != 0 && keys[slot] != key) {
            slot = (slot + 1) % kTable;
        }
        if (keys[slot] == key) {
            prefix = codes[slot];
            continue;
        }
        emit(prefix);
        prefix = data[i];
        if (next == 4096) {
            emit(kClear);
            std::fill(keys.begin(), keys.end(), 0u);
            size = 9;
            next = 258;
            continue;
        }
        keys[slot] = key;
        codes[slot] = next;
        if (next == 1u << size) {
            ++size;
        }
        ++next;
    }
    emit(prefix);
    // The decoder adds an entry for that code too, which may widen the end code.
    if (next == 1u << size && size < 12) {
        ++size;
    }
    emit(kEnd);
    if (bit_count != 0) {
        bytes.push_back(static_cast<char>(bits & 255));
    }
    out->push_back(8);
    for (usize i = 0; i < bytes.size(); i += 255) {
        const usize n = std::min<usize>(255, bytes.size() - i);
        out->push_back(static_cast<char>(n));
        out->append(bytes, i, n);
    }
    out->push_back(0);
}

} // namespace

std::string encode_gif(const std::vector<GifFrame>& frames, u32 width, u32 height, bool transparent,
                       bool loop) {
    std::vector<u8> palette, map;
    build_palette(frames, &palette, &map);
    std::string out = "GIF89a";
    put16(&out, width);
    put16(&out, height);
    out.push_back(static_cast<char>(0xF7)); // global palette of 256 colours
    out.append(2, '\0');
    out.append(reinterpret_cast<const char*>(palette.data()), palette.size());
    if (loop) {
        out.append("\x21\xFF\x0BNETSCAPE2.0\x03\x01", 16);
        out.append(3, '\0');
    }
    const usize pixels = usize{width} * height;
    std::vector<u8> index(pixels), before(pixels), data(pixels);
    for (usize n = 0; n < frames.size(); ++n) {
        const std::vector<u8>& px = frames[n].rgba;
        for (usize i = 0; i < pixels; ++i) {
            index[i] =
                transparent && px[i * 4 + 3] < 128 ? static_cast<u8>(kColors) : map[bin_of(&px[i * 4])];
        }
        // An opaque frame only stores what changed: the rest shows the frame before.
        for (usize i = 0; i < pixels; ++i) {
            data[i] = !transparent && n != 0 && index[i] == before[i] ? static_cast<u8>(kColors) : index[i];
        }
        out.append("\x21\xF9\x04", 3);
        out.push_back(transparent ? 0x09 : 0x05); // clear the picture afterwards, or keep it
        put16(&out, frames[n].delay);
        out.push_back(static_cast<char>(kColors));
        out.push_back(0);
        out.push_back(0x2C);
        put16(&out, 0);
        put16(&out, 0);
        put16(&out, width);
        put16(&out, height);
        out.push_back(0);
        put_lzw(&out, data);
        before.swap(index);
    }
    out.push_back(0x3B);
    return out;
}

} // namespace vf::render
