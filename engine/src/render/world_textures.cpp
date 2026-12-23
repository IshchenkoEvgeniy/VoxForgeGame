#include "render/world_textures.h"

#include "blocks/world_blocks.h"
#include "model/image.h"
#include "world/voxel_registry.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <map>

namespace vf::render {
namespace {

constexpr u32 kMaxSide = 64, kMaxLayers = 4096;

f32 to_linear(u32 c) {
    const f32 v = static_cast<f32>(c) / 255.0f;
    return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}
u32 to_srgb(f32 v) {
    const f32 c = v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
    return static_cast<u32>(std::clamp(c, 0.0f, 1.0f) * 255.0f + 0.5f);
}

// Half the side: colours are averaged as light, weighted by how much they cover.
void halve(const u32* src, u32 side, u32* dst) {
    const u32 half = side / 2;
    for (u32 y = 0; y < half; ++y) {
        for (u32 x = 0; x < half; ++x) {
            f32 sum[3] = {}, alpha = 0;
            for (u32 k = 0; k < 4; ++k) {
                const u32 c = src[(y * 2 + (k >> 1)) * side + x * 2 + (k & 1)];
                const f32 a = static_cast<f32>(c >> 24) / 255.0f;
                alpha += a;
                for (u32 i = 0; i < 3; ++i) {
                    sum[i] += to_linear(c >> (8 * i) & 255) * a;
                }
            }
            u32 out = static_cast<u32>(alpha / 4 * 255.0f + 0.5f) << 24;
            for (u32 i = 0; i < 3 && alpha > 0; ++i) {
                out |= to_srgb(sum[i] / alpha) << (8 * i);
            }
            dst[y * half + x] = out;
        }
    }
}

u32 name_color(std::string_view name) { // a calm colour of its own
    u32 h = 2166136261u;
    for (const char c : name) {
        h = (h ^ static_cast<u8>(c)) * 16777619u;
    }
    u32 out = 255u << 24;
    for (u32 i = 0; i < 3; ++i) {
        out |= (90 + (h >> (8 * i) & 255) * 90 / 255) << (8 * i);
    }
    return out;
}

} // namespace

u32 WorldLooks::layer_texels(u32 size) {
    u32 n = 0;
    for (u32 s = size; s != 0; s /= 2) {
        n += s * s;
    }
    return n;
}

WorldLooks build_looks(const world::VoxelRegistry& registry, const blocks::WorldBlocks& blocks,
                       std::vector<std::string>* warnings, const model::ImageFiles* images) {
    WorldLooks out;
    std::map<std::string, model::Image> files;
    for (const world::VoxelType& t : registry.types()) {
        for (const std::vector<std::string>& list : t.look.textures) {
            for (const std::string& path : list) {
                const auto [it, inserted] = files.try_emplace(path);
                if (!inserted) {
                    continue;
                }
                std::string error;
                const auto known =
                    images ? images->find(std::string_view(path).substr(path.find_last_of('/') + 1))
                           : model::ImageFiles::const_iterator{};
                if (images && known != images->end()) {
                    it->second = *known->second;
                } else if (!model::load_image(path, &it->second, &error)) {
                    warnings->push_back(std::format("{}: {}", path, error));
                    it->second = model::Image{};
                    continue;
                }
                const u32 side = static_cast<u32>(std::max(it->second.width, it->second.height));
                out.size = std::max(out.size, std::min(std::bit_ceil(side), kMaxSide));
            }
        }
    }
    for (const auto& picture : blocks.pictures()) {
        const u32 side = static_cast<u32>(std::max(picture->width, picture->height));
        out.size = std::max(out.size, std::min(std::bit_ceil(side), kMaxSide));
    }
    const u32 stride = WorldLooks::layer_texels(out.size);
    const auto add_layer = [&](const model::Image& img) {
        const usize at = out.texels.size();
        out.texels.resize(at + stride);
        for (u32 y = 0; y < out.size; ++y) {
            for (u32 x = 0; x < out.size; ++x) {
                u32 c = ((x ^ y) & 4) != 0 ? 0xFFFF00FFu : 0xFF000000u; // missing
                if (!img.pixels.empty()) { // whole pixels: the picture stays sharp
                    c = img.at(static_cast<i32>(x) * img.width / static_cast<i32>(out.size),
                               static_cast<i32>(y) * img.height / static_cast<i32>(out.size));
                }
                out.texels[at + y * out.size + x] = c;
            }
        }
        usize level = at;
        for (u32 s = out.size; s > 1; s /= 2) {
            halve(&out.texels[level], s, &out.texels[level + s * s]);
            level += s * s;
        }
        return out.layers++;
    };
    std::map<std::vector<std::string>, u32> lists; // variants lie in a row
    out.states.reserve(registry.state_count());
    for (const world::VoxelType& t : registry.types()) {
        StateLook look{};
        u32 entry[6];
        for (u32 f = 0; f < 6; ++f) {
            const std::vector<std::string>& list = t.look.textures[f];
            entry[f] = kNoLayer;
            if (list.empty()) {
                continue;
            }
            auto it = lists.find(list);
            if (it == lists.end()) {
                if (out.layers + list.size() > kMaxLayers) {
                    warnings->push_back(std::format("{}: more than {} pictures in all", t.name, kMaxLayers));
                    continue;
                }
                const u32 first = out.layers;
                for (const std::string& path : list) {
                    (void)add_layer(files.at(path));
                }
                it = lists.emplace(list, first).first;
            }
            entry[f] = it->second | static_cast<u32>(list.size()) << 16 | (t.look.rotates ? kLookTurns : 0);
        }
        look.color = t.look.has_color ? u32{t.look.color[0]} | u32{t.look.color[1]} << 8 |
                                            u32{t.look.color[2]} << 16 | 255u << 24
                                      : name_color(t.name);
        look.light = u32{t.light[0]} | u32{t.light[1]} << 8 | u32{t.light[2]} << 16;
        if ((t.flags & world::kVoxelOpaque) == 0) {
            look.light |= 1u << 24;
        }
        // Grass, flowers, vines: walked through, gone at a touch, no lamps and no ladders.
        if ((t.flags & (world::kVoxelSolid | world::kVoxelFluid | world::kVoxelClimbable)) == 0 &&
            t.hardness <= 0.2f && (t.light[0] | t.light[1] | t.light[2]) == 0) {
            look.light |= kLookPlant;
        }
        // The value of the axis property in each state: the last property changes fastest.
        u32 step = 1, count = 0;
        const std::vector<std::string>* values = nullptr;
        for (usize i = t.properties.size(); i-- > 0;) {
            if (!t.look.axis.empty() && t.properties[i].name == t.look.axis) {
                values = &t.properties[i].values;
                count = static_cast<u32>(values->size());
                break;
            }
            step *= static_cast<u32>(t.properties[i].values.size());
        }
        for (u32 s = 0; s < t.state_count; ++s) {
            const std::string axis = values ? (*values)[s / step % count] : "y";
            StateLook x = look;
            for (u32 f = 0; f < 6; ++f) {
                // The ends of the log (up and down) go to the faces of its axis.
                const u32 a = f >> 1;
                const u32 log = axis == "x" ? 0u : axis == "z" ? 2u : 1u;
                const u32 from = log == 1 ? f : a == log ? 2 + (f & 1) : a == 1 ? 4 + (f & 1) : f;
                x.face[f] = entry[from];
                // Along the log on every side: X lies across on Y and Z faces, Z only on X faces.
                if (log != 1 && a != log && (log == 0 || a == 0) && x.face[f] != kNoLayer) {
                    x.face[f] |= kLookSwap;
                }
            }
            out.states.push_back(x);
        }
    }
    std::vector<u32> layers;
    for (const auto& picture : blocks.pictures()) {
        const bool fits = out.layers < kMaxLayers;
        if (!fits) {
            warnings->push_back(std::format("of block models: more than {} pictures in all", kMaxLayers));
        }
        layers.push_back(fits ? add_layer(*picture) : kNoLayer);
    }
    out.quads.reserve(blocks.all_quads().size());
    for (u32 s = 0; s < registry.state_count(); ++s) {
        for (const blocks::WorldQuad& q : blocks.quads(s)) { // the ranges follow each other
            ModelQuad m{};
            for (usize a = 0; a < 3; ++a) {
                m.corner[a] = q.corner[a];
                m.right[a] = q.right[a];
                m.down[a] = q.down[a];
            }
            for (usize a = 0; a < 2; ++a) {
                m.uv[a] = q.uv[a];
                m.uv_right[a] = q.uv_right[a];
                m.uv_down[a] = q.uv_down[a];
            }
            m.layer = q.picture < 0 ? kNoLayer : layers[static_cast<usize>(q.picture)];
            m.state = s;
            m.face = q.face;
            out.quads.push_back(m);
        }
    }
    return out;
}

std::vector<u64> see_through_states(const world::VoxelRegistry& registry) {
    std::vector<u64> mask(world::kMaxVoxelStates / 64);
    for (u32 s = 0; s < registry.state_count(); ++s) {
        if ((registry.flags(static_cast<world::VoxelState>(s)) & world::kVoxelOccludes) == 0) {
            mask[s >> 6] |= u64{1} << (s & 63);
        }
    }
    return mask;
}

} // namespace vf::render
