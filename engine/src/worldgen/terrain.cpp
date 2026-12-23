#include "worldgen/terrain.h"

#include "core/noise.h"
#include "core/profiler.h"
#include "voxel/volume.h"

#include <algorithm>
#include <format>
#include <toml++/toml.hpp>

namespace vf::worldgen {
using namespace vf::noise;
namespace {

using voxel::kBrickSize;
using world::VoxelState;

constexpr u64 kHeightSalt = 0x68656967687400ull, kCaveSaltA = 0x6361766541ull, kCaveSaltB = 0x6361766542ull,
              kVeinSalt = 0x7665696E00ull, kRegionSalt = 0x726567696F6E00ull, kRidgeSalt = 0x726964676500ull,
              kPeakSalt = 0x7065616B00ull;
constexpr i32 kCaveStep = 4; // caves are sampled on a coarse lattice and interpolated
constexpr i32 kCaveSamples = kBrickSize / kCaveStep + 1;
constexpr i32 kSeabed = 8; // solid ground kept between a cave and a fluid above it

// ---- recipes ----

class Loader {
  public:
    Loader(const world::VoxelRegistry& registry, std::vector<std::string>* errors)
        : m_registry(registry), m_errors(errors) {}

    void parse(const world::ContentFile& f, std::string_view pack, std::vector<Terrain>* out) {
        m_path = f.path;
        const toml::parse_result parsed = toml::parse(f.text, f.path);
        if (!parsed) {
            m_errors->push_back(std::format("{}:{}: TOML syntax error: {}", f.path,
                                            parsed.error().source().begin.line,
                                            parsed.error().description()));
            return;
        }
        for (const auto& [key, node] : parsed.table()) {
            const toml::table* t = node.as_table();
            if (!t || !world::is_voxel_identifier(key.str())) {
                fail(node, std::format("'{}' must be a table with a name of a-z, 0-9 and _", key.str()));
                continue;
            }
            Terrain terrain;
            terrain.name = std::string(pack) + ":" + std::string(key.str());
            if (std::any_of(out->begin(), out->end(),
                            [&](const Terrain& o) { return o.name == terrain.name; })) {
                fail(node, std::format("terrain '{}' is defined twice", terrain.name));
                continue;
            }
            parse_terrain(*t, &terrain);
            terrain.fingerprint = fingerprint(terrain);
            out->push_back(std::move(terrain));
        }
    }

  private:
    void fail(const toml::node& n, const std::string& msg) {
        m_errors->push_back(std::format("{}:{}: {}", m_path, n.source().begin.line, msg));
    }

    // Keys of `node` must be in `allowed`; nullptr if it is not a table.
    const toml::table* table(const toml::node& node, std::string_view what,
                             std::initializer_list<std::string_view> allowed) {
        const toml::table* t = node.as_table();
        if (!t) {
            fail(node, std::format("'{}' must be a table", what));
            return nullptr;
        }
        for (const auto& [k, v] : *t) {
            if (std::find(allowed.begin(), allowed.end(), k.str()) == allowed.end()) {
                std::string list;
                for (const std::string_view a : allowed) {
                    list += (list.empty() ? "" : ", ") + std::string(a);
                }
                fail(v, std::format("unknown key '{}' in '{}' (allowed: {})", k.str(), what, list));
            }
        }
        return t;
    }

    i32 integer(const toml::table& t, std::string_view key, i32 lo, i32 hi, std::optional<i32> def) {
        const toml::node* n = t.get(key);
        if (!n && def) {
            return *def;
        }
        const auto v = n ? n->value_exact<i64>() : std::nullopt;
        if (!v || *v < lo || *v > hi) {
            fail(n ? *n : t, std::format("'{}' expects an integer {}..{}", key, lo, hi));
            return lo;
        }
        return static_cast<i32>(*v);
    }

    VoxelState state(const toml::table& t, std::string_view key) {
        const toml::node* n = t.get(key);
        const auto name = n ? n->value_exact<std::string>() : std::nullopt;
        VoxelState s = world::kAir;
        std::string error;
        if (!name) {
            fail(n ? *n : t, std::format("'{}' expects a voxel state, like \"core:granite\"", key));
        } else if (!m_registry.find_state(*name, &s, &error)) {
            fail(*n, error);
        }
        return s;
    }

    // [low, high]
    void range(const toml::table& t, std::string_view key, i32 lo, i32 hi, i32* a, i32* b) {
        const toml::node* n = t.get(key);
        const toml::array* arr = n ? n->as_array() : nullptr;
        const auto x = arr && arr->size() == 2 ? (*arr)[0].value_exact<i64>() : std::nullopt;
        const auto y = arr && arr->size() == 2 ? (*arr)[1].value_exact<i64>() : std::nullopt;
        if (!x || !y || *x < lo || *y > hi || *x > *y) {
            fail(n ? *n : t, std::format("'{}' expects [low, high] with integers {}..{}", key, lo, hi));
            return;
        }
        *a = static_cast<i32>(*x);
        *b = static_cast<i32>(*y);
    }

    void layers(const toml::table& root, std::vector<Terrain::Layer>* out) {
        const toml::node* n = root.get("surface");
        const toml::array* arr = n ? n->as_array() : nullptr;
        if (n && !arr) {
            fail(*n, "'surface' expects an array of { state, depth }");
        }
        for (usize i = 0; arr && i < arr->size(); ++i) {
            if (const toml::table* t = table((*arr)[i], "surface", {"state", "depth"})) {
                out->push_back({state(*t, "state"), integer(*t, "depth", 1, 256, 1)});
            }
        }
    }

    void parse_terrain(const toml::table& root, Terrain* out) {
        if (!table(
                root, out->name,
                {"height", "mountains", "surface", "peaks", "cliffs", "rock", "fluid", "caves", "veins"})) {
            return;
        }
        out->rock = state(root, "rock");
        if (const toml::node* n = root.get("height"); !n) {
            fail(root, "missing 'height' = { base, amplitude, scale, octaves }");
        } else if (const toml::table* t = table(*n, "height", {"base", "amplitude", "scale", "octaves"})) {
            out->base = integer(*t, "base", -100000, 100000, std::nullopt);
            out->amplitude = integer(*t, "amplitude", 0, 4096, 0);
            out->scale = integer(*t, "scale", 2, 65536, 256);
            out->octaves = static_cast<u32>(integer(*t, "octaves", 1, 8, 4));
        }
        layers(root, &out->surface);
        if (const toml::node* n = root.get("mountains")) {
            if (const toml::table* t = table(*n, "mountains", {"amplitude", "scale", "from"})) {
                out->mountain_amplitude = integer(*t, "amplitude", 1, 4096, std::nullopt);
                out->mountain_scale = integer(*t, "scale", 16, 65536, 1024);
                out->mountain_from = integer(*t, "from", -100, 100, 10) * kOne / 100;
            }
        }
        if (const toml::node* n = root.get("peaks")) {
            if (const toml::table* t = table(*n, "peaks", {"from", "surface"})) {
                out->peak_from = integer(*t, "from", -100000, 100000, std::nullopt);
                layers(*t, &out->peak);
            }
        }
        if (const toml::node* n = root.get("cliffs")) {
            if (const toml::table* t = table(*n, "cliffs", {"state", "slope"})) {
                out->cliff = state(*t, "state");
                out->cliff_slope = integer(*t, "slope", 10, 1000, 100) * kOne / 100;
            }
        }
        if (const toml::node* n = root.get("fluid")) {
            if (const toml::table* t = table(*n, "fluid", {"state", "level"})) {
                out->fluid = state(*t, "state");
                out->fluid_level = integer(*t, "level", -100000, 100000, std::nullopt);
            }
        }
        if (const toml::node* n = root.get("caves")) {
            if (const toml::table* t = table(*n, "caves", {"scale", "width"})) {
                out->cave_scale = integer(*t, "scale", 8, 1024, 48);
                out->cave_width = integer(*t, "width", 1, 50, 8) * kOne / 100;
            }
        }
        if (const toml::node* n = root.get("veins")) {
            const toml::array* arr = n->as_array();
            if (!arr) {
                fail(*n, "'veins' expects an array of tables");
            }
            for (usize i = 0; arr && i < arr->size(); ++i) {
                if (const toml::table* t = table((*arr)[i], "veins", {"state", "radius", "per_chunk", "y"})) {
                    Terrain::Vein v{state(*t, "state"), 1, 1, 1, 0, 0};
                    range(*t, "radius", 1, 16, &v.radius_min, &v.radius_max);
                    v.per_chunk = static_cast<u32>(integer(*t, "per_chunk", 1, 16, 1));
                    range(*t, "y", -100000, 100000, &v.min_y, &v.max_y);
                    out->veins.push_back(v);
                }
            }
        }
    }

    u64 fingerprint(const Terrain& t) const {
        std::string s = std::format("{};{};{};{};{};{};{};{};{};{}", kTerrainVersion, t.name, t.base,
                                    t.amplitude, t.scale, t.octaves, m_registry.state_name(t.rock),
                                    m_registry.state_name(t.fluid), t.fluid_level, t.cave_scale);
        s += std::format(";{}", t.cave_width);
        for (const Terrain::Layer& l : t.surface) {
            s += std::format(";l {} {}", m_registry.state_name(l.state), l.depth);
        }
        for (const Terrain::Vein& v : t.veins) {
            s += std::format(";v {} {} {} {} {} {}", m_registry.state_name(v.state), v.radius_min,
                             v.radius_max, v.per_chunk, v.min_y, v.max_y);
        }
        // Only what a recipe uses: older recipes keep their fingerprint.
        if (t.mountain_amplitude != 0) {
            s += std::format(";m {} {} {}", t.mountain_amplitude, t.mountain_scale, t.mountain_from);
        }
        for (const Terrain::Layer& l : t.peak) {
            s += std::format(";p {} {} {}", t.peak_from, m_registry.state_name(l.state), l.depth);
        }
        if (t.cliff_slope != 0) {
            s += std::format(";c {} {}", m_registry.state_name(t.cliff), t.cliff_slope);
        }
        u64 h = 0xCBF29CE484222325ull;
        for (const char c : s) {
            h = (h ^ static_cast<u8>(c)) * 0x100000001B3ull;
        }
        return h;
    }

    const world::VoxelRegistry& m_registry;
    std::vector<std::string>* m_errors;
    std::string_view m_path;
};

// ---- stages ----

struct Build {
    const Terrain& t;
    u64 seed;
    IVec3 origin;                        // of the chunk, in voxels
    i32 height[kBrickSize * kBrickSize]; // by x | z << 5
    bool steep[kBrickSize * kBrickSize]; // shows the cliff
    u32 values[voxel::kBrickVolume];
};

void layers(Build& b) {
    const Terrain& t = b.t;
    for (i32 z = 0; z < kBrickSize; ++z) {
        for (i32 x = 0; x < kBrickSize; ++x) {
            const i32 h = b.height[x | z << 5];
            const std::vector<Terrain::Layer>* surface = &t.surface;
            if (!t.peak.empty() && h > t.peak_from - 8) { // an uneven border
                const i32 n = noise2(mix(b.seed ^ kPeakSalt), b.origin.x + x, b.origin.z + z, 12);
                surface = h + (n * 8 >> 16) > t.peak_from ? &t.peak : surface;
            }
            const bool steep = b.steep[x | z << 5];
            for (i32 y = 0; y < kBrickSize; ++y) {
                const i32 wy = b.origin.y + y;
                VoxelState s = t.rock;
                if (wy >= h) {
                    s = wy < t.fluid_level ? t.fluid : world::kAir;
                } else {
                    i32 depth = h - 1 - wy;
                    for (const Terrain::Layer& l : *surface) {
                        if (depth < l.depth) {
                            s = steep ? t.cliff : l.state;
                            break;
                        }
                        depth -= l.depth;
                    }
                }
                b.values[voxel::local_index(static_cast<u32>(x), static_cast<u32>(y), static_cast<u32>(z))] =
                    s;
            }
        }
    }
}

// Each neighbour places its own veins; this chunk draws the parts that reach into it. The order is
// by absolute position, so overlapping veins look the same from both sides of a border.
void veins(Build& b) {
    const IVec3 c = world::VoxelWorld::chunk_of(b.origin);
    for (usize k = 0; k < b.t.veins.size(); ++k) {
        const Terrain::Vein& v = b.t.veins[k];
        if (v.min_y >= v.max_y || b.origin.y - 16 >= v.max_y || b.origin.y + kBrickSize + 16 <= v.min_y) {
            continue;
        }
        const u64 salt = mix(b.seed ^ (kVeinSalt + k));
        for (i32 n = 0; n < 27; ++n) {
            const IVec3 from{c.x + n % 3 - 1, c.y + n / 9 - 1, c.z + n / 3 % 3 - 1};
            u64 h = hash3(salt, from.x, from.y, from.z);
            for (u32 i = 0; i < v.per_chunk; ++i) {
                h = mix(h + 0x9E3779B97F4A7C15ull);
                const i32 r =
                    v.radius_min +
                    static_cast<i32>((h >> 15 & 0xFFFF) % static_cast<u64>(v.radius_max - v.radius_min + 1));
                const IVec3 p{(from.x - c.x) * kBrickSize + static_cast<i32>(h & 31),
                              (from.y - c.y) * kBrickSize + static_cast<i32>(h >> 5 & 31),
                              (from.z - c.z) * kBrickSize +
                                  static_cast<i32>(h >> 10 & 31)}; // local to this chunk
                if (b.origin.y + p.y < v.min_y || b.origin.y + p.y >= v.max_y) {
                    continue;
                }
                const auto lo = [r](i32 q) { return std::max(0, q - r); };
                const auto hi = [r](i32 q) { return std::min(kBrickSize - 1, q + r); };
                for (i32 y = lo(p.y); y <= hi(p.y); ++y) {
                    for (i32 z = lo(p.z); z <= hi(p.z); ++z) {
                        for (i32 x = lo(p.x); x <= hi(p.x); ++x) {
                            const i32 dx = x - p.x, dy = y - p.y, dz = z - p.z;
                            u32& cell = b.values[voxel::local_index(static_cast<u32>(x), static_cast<u32>(y),
                                                                    static_cast<u32>(z))];
                            if (dx * dx + dy * dy + dz * dz <= r * r && cell == b.t.rock) {
                                cell = v.state;
                            }
                        }
                    }
                }
            }
        }
    }
}

// Tunnels run where two noise fields are both near zero.
void caves(Build& b) {
    const Terrain& t = b.t;
    i32 field[2][kCaveSamples * kCaveSamples * kCaveSamples];
    const u64 salts[2] = {mix(b.seed ^ kCaveSaltA), mix(b.seed ^ kCaveSaltB)};
    for (int f = 0; f < 2; ++f) {
        i32* out = field[f];
        // Gradient noise is 0 at the corners of its cells: shifted, or both fields would meet there and
        // put a cave on every corner of a regular grid.
        const i32 shift = f * t.cave_scale / 2;
        for (i32 y = 0; y < kCaveSamples; ++y) {
            for (i32 z = 0; z < kCaveSamples; ++z) {
                for (i32 x = 0; x < kCaveSamples; ++x) {
                    // Twice as dense vertically: tunnels are wider than high.
                    *out++ = noise3(salts[f], b.origin.x + x * kCaveStep + shift,
                                    2 * (b.origin.y + y * kCaveStep) + shift,
                                    b.origin.z + z * kCaveStep + shift, t.cave_scale);
                }
            }
        }
    }
    constexpr i32 kRow = kCaveSamples, kLayer = kCaveSamples * kCaveSamples;
    for (i32 y = 0; y < kBrickSize; ++y) {
        const i32 fy = y % kCaveStep, wy = b.origin.y + y;
        for (i32 z = 0; z < kBrickSize; ++z) {
            const i32 fz = z % kCaveStep;
            for (i32 cx = 0; cx < kCaveSamples - 1; ++cx) {
                i32 a[2], d[2]; // value at the start of the cell and its step along X, times 64
                for (int f = 0; f < 2; ++f) {
                    const i32* s = field[f] + y / kCaveStep * kLayer + z / kCaveStep * kRow + cx;
                    const auto side = [&](i32 dx) {
                        return (s[dx] * (kCaveStep - fz) + s[dx + kRow] * fz) * (kCaveStep - fy) +
                               (s[dx + kLayer] * (kCaveStep - fz) + s[dx + kLayer + kRow] * fz) * fy;
                    };
                    a[f] = side(0) * kCaveStep;
                    d[f] = side(1) - side(0);
                }
                const i32 limit = t.cave_width * 64;
                for (i32 i = 0; i < kCaveStep; ++i) {
                    if (std::abs(a[0] + d[0] * i) >= limit || std::abs(a[1] + d[1] * i) >= limit) {
                        continue;
                    }
                    const i32 x = cx * kCaveStep + i, h = b.height[x | z << 5];
                    if (wy < (h < t.fluid_level ? h - kSeabed : h)) {
                        b.values[voxel::local_index(static_cast<u32>(x), static_cast<u32>(y),
                                                    static_cast<u32>(z))] = world::kAir;
                    }
                }
            }
        }
    }
}

} // namespace

bool load_terrains(std::span<const world::ContentPack> packs, const world::VoxelRegistry& registry,
                   std::vector<Terrain>* out, std::vector<std::string>* errors) {
    const usize before = errors->size();
    std::vector<Terrain> terrains;
    Loader loader(registry, errors);
    for (const world::ContentPack& p : packs) {
        // The manifest was checked with the voxel types.
        const toml::parse_result manifest = toml::parse(p.manifest.text);
        const std::string pack = manifest ? manifest.table()["name"].value_or(std::string()) : std::string();
        for (const world::ContentFile& f : p.worldgen) {
            loader.parse(f, pack, &terrains);
        }
    }
    if (errors->size() != before) {
        return false;
    }
    std::sort(terrains.begin(), terrains.end(),
              [](const Terrain& a, const Terrain& b) { return a.name < b.name; });
    *out = std::move(terrains);
    return true;
}

i32 terrain_height(const Terrain& t, u64 seed, i32 x, i32 z) {
    const i64 n = fractal2(mix(seed ^ kHeightSalt), x, z, t.scale, t.octaves);
    i32 h = t.base + static_cast<i32>(n * t.amplitude >> 16);
    if (t.mountain_amplitude != 0) {
        const i64 region = fractal2(mix(seed ^ kRegionSalt), x, z, t.mountain_scale, 2);
        const i64 u = std::clamp<i64>((region - t.mountain_from) * 4, 0, kOne);
        if (u > 0) {
            const i64 mask = (u * u >> 16) * (3 * i64{kOne} - 2 * u) >> 16;
            // Ridges run where the noise is 0; their tops are round, so one can walk there.
            const i32 ridge = fractal2(mix(seed ^ kRidgeSalt), x, z, t.mountain_scale / 2, 4);
            const i64 r = std::max<i64>(0, kOne - 2 * std::abs(i64{ridge}));
            const i64 rise = (r * r >> 16) * (3 * i64{kOne} - 2 * r) >> 16;
            h += static_cast<i32>((rise * mask >> 16) * t.mountain_amplitude >> 16);
        }
    }
    return h;
}

std::unique_ptr<world::Chunk> generate_chunk(const Terrain& t, u64 seed,
                                             const world::ChannelRegistry& channels, IVec3 chunk) {
    VF_PROFILE_SCOPE("generate chunk");
    auto out = std::make_unique<world::Chunk>(chunk);
    const auto b = std::unique_ptr<Build>(
        new Build{t, seed, {chunk.x * kBrickSize, chunk.y * kBrickSize, chunk.z * kBrickSize}, {}, {}, {}});
    const i32 bottom = b->origin.y;
    if (bottom >= t.base + t.amplitude + t.mountain_amplitude &&
        (t.fluid == world::kAir || bottom >= t.fluid_level)) {
        return out; // above everything
    }
    i32 highest = INT32_MIN;
    for (i32 z = 0; z < kBrickSize; ++z) {
        for (i32 x = 0; x < kBrickSize; ++x) {
            b->height[x | z << 5] = terrain_height(t, seed, b->origin.x + x, b->origin.z + z);
            highest = std::max(highest, b->height[x | z << 5]);
        }
    }
    if (bottom >= highest && (t.fluid == world::kAir || bottom >= t.fluid_level)) {
        return out;
    }
    if (t.cliff_slope > 0 && bottom < highest) {
        constexpr i32 kSide = kBrickSize + 2; // the neighbours decide too: computed, not read
        i32 wide[kSide * kSide];
        for (i32 z = 0; z < kSide; ++z) {
            for (i32 x = 0; x < kSide; ++x) {
                const bool inside = x > 0 && x <= kBrickSize && z > 0 && z <= kBrickSize;
                wide[x + z * kSide] = inside
                                          ? b->height[(x - 1) | (z - 1) << 5]
                                          : terrain_height(t, seed, b->origin.x + x - 1, b->origin.z + z - 1);
            }
        }
        for (i32 z = 0; z < kBrickSize; ++z) {
            for (i32 x = 0; x < kBrickSize; ++x) {
                const i32* at = wide + (x + 1) + (z + 1) * kSide;
                const i64 dx = at[1] - at[-1], dz = at[kSide] - at[-kSide]; // over two voxels
                const i64 limit = 2 * i64{t.cliff_slope};
                b->steep[x | z << 5] = (dx * dx + dz * dz) * kOne * kOne > limit * limit;
            }
        }
    }
    layers(*b);
    if (bottom < highest) {
        veins(*b);
        if (t.cave_scale > 0) {
            caves(*b);
        }
    }
    out->assign(channels, world::kBlocks, b->values);
    return out;
}

} // namespace vf::worldgen
