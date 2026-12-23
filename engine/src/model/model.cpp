#include "model/model.h"

#include <bit>
#include <cmath>
#include <cstring>

namespace vf::model {
namespace {

struct NamedColor {
    const char* name;
    u32 rgb;
};

// The default palette of a new model: a gray ramp, hues, earth and skin tones. Agents and people
// refer to these by name ("red", "skin"); games replace the palette from their content.
constexpr NamedColor kDefaultPalette[] = {
    {"white", 0xF2F2F2},     {"light_gray", 0xBFBFBF}, {"gray", 0x8C8C8C},      {"dark_gray", 0x595959},
    {"charcoal", 0x333333},  {"black", 0x141414},      {"red", 0xD63A2F},       {"dark_red", 0x8A1F1A},
    {"orange", 0xE8822A},    {"yellow", 0xF2D13D},     {"gold", 0xC9A227},      {"lime", 0x8CCF3F},
    {"green", 0x3E9C3A},     {"dark_green", 0x24592A}, {"teal", 0x2A9D8F},      {"cyan", 0x4CC9E0},
    {"sky", 0x7FB8F0},       {"blue", 0x2F5FD0},       {"dark_blue", 0x1D2F73}, {"indigo", 0x4B3BA8},
    {"purple", 0x8044B8},    {"magenta", 0xC23FA6},    {"pink", 0xF09AB8},      {"skin", 0xE8B48F},
    {"skin_dark", 0x9C6B4A}, {"tan", 0xC9A878},        {"brown", 0x7A4E2D},     {"dark_brown", 0x4A2E1A},
    {"wood", 0x9E7044},      {"stone", 0x7D7A73},      {"sand", 0xDCC896},      {"grass", 0x5E9B3A},
};

u64 mix(u64 h, u64 v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    h ^= h >> 31;
    h *= 0xBF58476D1CE4E5B9ull;
    h ^= h >> 29;
    return h;
}

u64 mix_str(u64 h, std::string_view s) {
    h = mix(h, s.size());
    for (const char c : s) {
        h = mix(h, static_cast<u8>(c));
    }
    return h;
}

i32 hex_digit(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

} // namespace

const char* material_name(Material m) {
    switch (m) {
    case Material::Diffuse:
        return "diffuse";
    case Material::Metal:
        return "metal";
    case Material::Emissive:
        return "emissive";
    case Material::Glass:
        return "glass";
    }
    return "diffuse";
}

bool parse_material(std::string_view s, Material* out) {
    for (const Material m : {Material::Diffuse, Material::Metal, Material::Emissive, Material::Glass}) {
        if (s == material_name(m)) {
            *out = m;
            return true;
        }
    }
    return false;
}

bool parse_hex_color(std::string_view s, u8* r, u8* g, u8* b, u8* a) {
    if ((s.size() != 7 && s.size() != 9) || s[0] != '#') {
        return false;
    }
    u8 out[4] = {0, 0, 0, 255};
    for (usize i = 0; i < (s.size() - 1) / 2; ++i) {
        const i32 hi = hex_digit(s[1 + 2 * i]), lo = hex_digit(s[2 + 2 * i]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[i] = static_cast<u8>(hi * 16 + lo);
    }
    *r = out[0];
    *g = out[1];
    *b = out[2];
    *a = out[3];
    return true;
}

std::string format_hex_color(const PaletteEntry& e) {
    constexpr char kHex[] = "0123456789abcdef";
    std::string s = "#";
    for (const u8 c : {e.r, e.g, e.b}) {
        s += kHex[c >> 4];
        s += kHex[c & 15];
    }
    if (e.a != 255) {
        s += kHex[e.a >> 4];
        s += kHex[e.a & 15];
    }
    return s;
}

Model Model::make_default(std::string_view name) {
    Model m;
    m.name = name.empty() ? "untitled" : std::string(name);
    m.palette.push_back(PaletteEntry{0, 0, 0, 0, Material::Diffuse, 0.8f, 0.0f, "empty"});
    for (const NamedColor& c : kDefaultPalette) {
        PaletteEntry e;
        e.r = static_cast<u8>(c.rgb >> 16);
        e.g = static_cast<u8>(c.rgb >> 8);
        e.b = static_cast<u8>(c.rgb);
        e.name = c.name;
        m.palette.push_back(e);
    }
    Part body;
    body.id = m.next_part_id++;
    body.name = "body";
    m.parts.push_back(std::move(body));
    return m;
}

Part* Model::find_part(u32 id) {
    for (Part& p : parts) {
        if (p.id == id) {
            return &p;
        }
    }
    return nullptr;
}

const Part* Model::find_part(u32 id) const {
    return const_cast<Model*>(this)->find_part(id);
}

Part* Model::find_part(std::string_view n) {
    for (Part& p : parts) {
        if (p.name == n) {
            return &p;
        }
    }
    return nullptr;
}

u32 Model::find_color(std::string_view n) const {
    if (n.empty()) {
        return 0;
    }
    for (u32 i = 1; i < palette.size(); ++i) {
        if (palette[i].name == n) {
            return i;
        }
    }
    return 0;
}

u32 Model::find_or_add_rgba(u8 r, u8 g, u8 b, u8 a) {
    for (u32 i = 1; i < palette.size(); ++i) {
        const PaletteEntry& e = palette[i];
        if (e.r == r && e.g == g && e.b == b && e.a == a) {
            return i;
        }
    }
    if (palette.size() >= kMaxPalette) {
        return 0;
    }
    PaletteEntry e;
    e.r = r;
    e.g = g;
    e.b = b;
    e.a = a;
    palette.push_back(e);
    return static_cast<u32>(palette.size() - 1);
}

u64 Model::voxel_count() const {
    u64 n = 0;
    for (const Part& p : parts) {
        n += p.shown().count();
    }
    return n;
}

IBox Model::bounds() const {
    IBox out = IBox::none();
    for (const Part& p : parts) {
        if (!p.visible) {
            continue;
        }
        const IBox b = p.shown().bounds();
        if (!b.empty() && !p.placed.identity()) {
            for (u32 i = 0; i < 8; ++i) {
                const Vec3 c = p.placed.point({static_cast<f32>(i & 1 ? b.max.x + 1 : b.min.x),
                                               static_cast<f32>(i & 2 ? b.max.y + 1 : b.min.y),
                                               static_cast<f32>(i & 4 ? b.max.z + 1 : b.min.z)});
                IVec3 v{static_cast<i32>(std::floor(c[0])), static_cast<i32>(std::floor(c[1])),
                        static_cast<i32>(std::floor(c[2]))};
                out.extend(IBox::point(v));
            }
        } else if (!b.empty()) {
            out.extend(IBox{b.min + p.offset, b.max + p.offset});
        }
    }
    return out;
}

u64 Model::hash() const {
    u64 h = mix(0, 0x766D6F64656C0001ull); // "vmodel" + version
    h = mix_str(h, name);
    h = mix(h, std::bit_cast<u32>(voxel_size));
    h = mix(h, palette.size());
    for (const PaletteEntry& e : palette) {
        h = mix(h, (u64{e.r} << 24) | (u64{e.g} << 16) | (u64{e.b} << 8) | e.a);
        h = mix(h, static_cast<u64>(e.material));
        h = mix(h, std::bit_cast<u32>(e.roughness));
        h = mix(h, std::bit_cast<u32>(e.emission));
        h = mix_str(h, e.name);
    }
    h = mix(h, next_part_id);
    h = mix(h, parts.size());
    for (const Part& p : parts) {
        h = mix(h, p.id);
        h = mix_str(h, p.name);
        h = mix(h, p.parent);
        h = mix(h, static_cast<u32>(p.offset.x));
        h = mix(h, static_cast<u32>(p.offset.y));
        h = mix(h, static_cast<u32>(p.offset.z));
        h = mix(h, (p.visible ? 1u : 0u) | (p.locked ? 2u : 0u));
        h = p.volume.hash(h);
        if (!p.modifiers.empty() || p.next_modifier_id != 1) { // models without modifiers keep their hash
            h = mix(h, p.next_modifier_id);
            for (const Modifier& m : p.modifiers) {
                h = mix(h, modifier_hash(m));
            }
        }
    }
    for (const Part& p : parts) { // models without a rig keep their hash
        if (p.bone != 0 || p.has_pivot) {
            h = mix(h, u64{p.id} << 32 | p.bone);
            for (usize c = 0; c < 3; ++c) {
                h = mix(h, p.has_pivot ? std::bit_cast<u32>(p.pivot[c]) : 0x7FC00000u);
            }
        }
    }
    for (const Part& p : parts) { // the same for models without options
        if (!p.option.empty()) {
            h = mix(h, p.id);
            for (const char c : p.option) {
                h = mix(h, static_cast<u8>(c));
            }
        }
    }
    if (!rig.empty()) {
        h = rig.hash(h);
    }
    if (next_reference_id != 1) {
        h = mix(h, next_reference_id);
        for (const Reference& r : references) {
            h = mix_str(mix_str(mix(h, r.id), r.name), r.path);
            h = mix(h, u64{r.axis} | (r.flip ? 16u : 0u) | (r.visible ? 32u : 0u));
            for (const f32 x : {r.center[0], r.center[1], r.center[2], r.width, r.opacity}) {
                h = mix(h, std::bit_cast<u32>(x));
            }
        }
    }
    return h;
}

std::vector<u64> glass_mask(const Model& m) {
    std::vector<u64> mask;
    for (usize i = 1; i < m.palette.size(); ++i) {
        if (m.palette[i].material == Material::Glass) {
            mask.resize(1024);
            mask[i >> 6] |= u64{1} << (i & 63);
        }
    }
    return mask;
}

} // namespace vf::model
