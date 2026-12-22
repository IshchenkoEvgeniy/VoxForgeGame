#include "model/image.h"

#include "model/model.h"
#include "platform/platform.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <stb_image.h>
#include <stb_image_write.h>
#include <unordered_map>

namespace vf::model {
namespace {

constexpr usize kMaxImageBytes = 256u << 20;

struct ColorCount {
    u32 rgb;
    u64 count;
};

i32 channel(u32 c, i32 k) {
    return static_cast<i32>(c >> (8 * k) & 0xFF);
}

i32 distance(u32 a, u32 b) {
    i32 d = 0;
    for (i32 k = 0; k < 3; ++k) {
        const i32 x = channel(a, k) - channel(b, k);
        d += x * x;
    }
    return d;
}

// Median cut: splits the box with the widest channel until there are `max` boxes; each colour maps
// to the mean of its box. `list` is sorted by rgb, so the result does not depend on hashing.
void median_cut(std::vector<ColorCount>& list, usize max, std::unordered_map<u32, u32>* mapped) {
    struct Range {
        usize begin, end;
        i32 axis, width;
    };
    auto measure = [&](usize b, usize e) {
        Range r{b, e, 0, -1};
        for (i32 k = 0; k < 3; ++k) {
            i32 lo = 255, hi = 0;
            for (usize i = b; i < e; ++i) {
                lo = std::min(lo, channel(list[i].rgb, k));
                hi = std::max(hi, channel(list[i].rgb, k));
            }
            if (hi - lo > r.width) {
                r.width = hi - lo;
                r.axis = k;
            }
        }
        return r;
    };
    std::vector<Range> ranges{measure(0, list.size())};
    while (ranges.size() < max) {
        usize widest = 0;
        for (usize i = 1; i < ranges.size(); ++i) {
            if (ranges[i].width > ranges[widest].width) {
                widest = i;
            }
        }
        const Range r = ranges[widest];
        if (r.width <= 0) {
            break;
        }
        std::sort(list.begin() + static_cast<std::ptrdiff_t>(r.begin),
                  list.begin() + static_cast<std::ptrdiff_t>(r.end),
                  [&](const ColorCount& a, const ColorCount& b) {
                      const i32 x = channel(a.rgb, r.axis), y = channel(b.rgb, r.axis);
                      return x != y ? x < y : a.rgb < b.rgb;
                  });
        u64 total = 0;
        for (usize i = r.begin; i < r.end; ++i) {
            total += list[i].count;
        }
        usize cut = r.begin + 1;
        for (u64 sum = list[r.begin].count; cut + 1 < r.end && sum * 2 < total; ++cut) {
            sum += list[cut].count;
        }
        ranges[widest] = measure(r.begin, cut);
        ranges.push_back(measure(cut, r.end));
    }
    for (const Range& r : ranges) {
        u64 sum[3] = {}, n = 0;
        for (usize i = r.begin; i < r.end; ++i) {
            for (i32 k = 0; k < 3; ++k) {
                sum[k] += static_cast<u64>(channel(list[i].rgb, k)) * list[i].count;
            }
            n += list[i].count;
        }
        u32 mean = 0;
        for (i32 k = 0; k < 3; ++k) {
            mean |= static_cast<u32>((sum[k] + n / 2) / n) << (8 * k);
        }
        for (usize i = r.begin; i < r.end; ++i) {
            (*mapped)[list[i].rgb] = mean;
        }
    }
}

} // namespace

bool decode_image(std::string_view data, Image* out, std::string* error) {
    int w = 0, h = 0, channels = 0;
    if (data.size() > kMaxImageBytes) {
        *error = "the picture file is larger than 256 MB";
        return false;
    }
    const auto* bytes = reinterpret_cast<const stbi_uc*>(data.data());
    if (!stbi_info_from_memory(bytes, static_cast<int>(data.size()), &w, &h, &channels)) {
        *error = "not a PNG or JPEG picture";
        return false;
    }
    if (w <= 0 || h <= 0 || w > kMaxImageSide || h > kMaxImageSide) {
        *error = std::format("the picture is {}x{}, the limit is {} pixels a side", w, h, kMaxImageSide);
        return false;
    }
    stbi_uc* px = stbi_load_from_memory(bytes, static_cast<int>(data.size()), &w, &h, &channels, 4);
    if (!px) {
        *error = std::format("damaged picture: {}", stbi_failure_reason());
        return false;
    }
    out->width = w;
    out->height = h;
    const usize count = static_cast<usize>(w) * static_cast<usize>(h);
    out->pixels.resize(count);
    for (usize i = 0; i < count; ++i) {
        out->pixels[i] = pack_rgba(px[4 * i], px[4 * i + 1], px[4 * i + 2], px[4 * i + 3]);
    }
    stbi_image_free(px);
    return true;
}

bool load_image(std::string_view path, Image* out, std::string* error) {
    std::string data, why;
    if (!platform::file_read_all(path, &data, kMaxImageBytes, error)) {
        return false;
    }
    if (!decode_image(data, out, &why)) {
        *error = std::format("{}: {}", path, why);
        return false;
    }
    return true;
}

std::string encode_png(const Image& img) {
    std::string out;
    const auto append = [](void* ctx, void* data, int size) {
        static_cast<std::string*>(ctx)->append(static_cast<const char*>(data), static_cast<usize>(size));
    };
    if (!stbi_write_png_to_func(append, &out, img.width, img.height, 4, img.pixels.data(), img.width * 4)) {
        out.clear();
    }
    return out;
}

Image resize_image(const Image& img, i32 width, i32 height) {
    Image out;
    out.width = width;
    out.height = height;
    out.pixels.reserve(static_cast<usize>(width) * static_cast<usize>(height));
    for (i32 y = 0; y < height; ++y) {
        const i32 sy = static_cast<i32>((2 * static_cast<i64>(y) + 1) * img.height / (2 * height));
        for (i32 x = 0; x < width; ++x) {
            out.pixels.push_back(
                img.at(static_cast<i32>((2 * static_cast<i64>(x) + 1) * img.width / (2 * width)), sy));
        }
    }
    return out;
}

bool quantize_to_palette(Model& m, const std::vector<u32>& colors, u32 max_colors, std::vector<u16>* out,
                         std::string* error) {
    constexpr u32 kRgb = 0xFFFFFF;
    std::unordered_map<u32, u64> counts;
    for (const u32 c : colors) {
        if (c >> 24 >= 128) {
            ++counts[c & kRgb];
        }
    }
    std::vector<ColorCount> list;
    list.reserve(counts.size());
    for (const auto& [rgb, n] : counts) {
        list.push_back({rgb, n});
    }
    std::sort(list.begin(), list.end(), [](ColorCount a, ColorCount b) { return a.rgb < b.rgb; });

    std::unordered_map<u32, u32> mapped; // source rgb -> reduced rgb
    if (max_colors != 0 && list.size() > max_colors) {
        median_cut(list, max_colors, &mapped);
        std::sort(list.begin(), list.end(), [](ColorCount a, ColorCount b) { return a.rgb < b.rgb; });
    }
    std::unordered_map<u32, u16> index; // source rgb -> palette index
    for (const ColorCount& c : list) {
        const auto it = mapped.find(c.rgb);
        const u32 rgb = it == mapped.end() ? c.rgb : it->second;
        u32 i = 0;
        if (max_colors == 0) {
            i32 best = 0;
            for (u32 k = 1; k < m.palette.size(); ++k) {
                const PaletteEntry& e = m.palette[k];
                const i32 d = distance(rgb, pack_rgba(e.r, e.g, e.b, 0));
                if (i == 0 || d < best) {
                    best = d;
                    i = k;
                }
            }
        } else {
            i = m.find_or_add_rgba(static_cast<u8>(rgb), static_cast<u8>(rgb >> 8),
                                   static_cast<u8>(rgb >> 16), 255);
        }
        if (i == 0) {
            *error = max_colors == 0 ? "the palette has no colours to use: pass 'colors' > 0"
                                     : std::format("the palette is full ({} entries)", kMaxPalette);
            return false;
        }
        index[c.rgb] = static_cast<u16>(i);
    }
    out->resize(colors.size());
    for (usize i = 0; i < colors.size(); ++i) {
        (*out)[i] = colors[i] >> 24 >= 128 ? index[colors[i] & kRgb] : u16{0};
    }
    return true;
}

} // namespace vf::model
