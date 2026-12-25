#include "worldgen/terrain.h"

#include "core/noise.h"
#include "core/profiler.h"
#include "voxel/volume.h"
#include "worldgen/sites.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <map>
#include <toml++/toml.hpp>

namespace vf::worldgen {
using namespace vf::noise;
namespace {

using voxel::kBrickSize;
using world::VoxelState;

constexpr u64 kHeightSalt = 0x68656967687400ull, kCaveSaltA = 0x6361766541ull, kCaveSaltB = 0x6361766542ull,
              kVeinSalt = 0x7665696E00ull, kRegionSalt = 0x726567696F6E00ull, kRidgeSalt = 0x726964676500ull,
              kPeakSalt = 0x7065616B00ull, kTemperatureSalt = 0x74656D7000ull,
              kMoistureSalt = 0x6D6F697300ull, kBorderSalt = 0x626F7264657200ull,
              kPatchSalt = 0x706174636800ull, kPlantSalt = 0x706C616E7400ull, kCoverSalt = 0x636F76657200ull,
              kClumpSalt = 0x636C756D7000ull;
constexpr u64 kHallSalt = 0x68616C6C7300ull, kCleftSaltA = 0x636C65667441ull, kCleftSaltB = 0x636C65667442ull,
              kFloorSalt = 0x666C6F6F7200ull, kCeilingSalt = 0x6365696C696E67ull,
              kScatterSalt = 0x7363617474657200ull;
constexpr i32 kHallFine = 24;
constexpr i32 kCaveStep = 4; // caves are sampled on a coarse lattice and interpolated
constexpr i32 kCaveSamples = kBrickSize / kCaveStep + 1;
constexpr i32 kClimateStep = 8; // so is the climate
constexpr i32 kClimateSamples = (kBrickSize + 2 * kStructureReach) / kClimateStep + 1;
constexpr i32 kSeabed = 8; // solid ground kept between a cave and a fluid above it

// ---- recipes ----

class Loader {
  public:
    Loader(const world::VoxelRegistry& registry, std::vector<std::string>* errors,
           const world::BlueprintSet* blueprints)
        : m_registry(registry), m_errors(errors), m_blueprints(blueprints) {}

    const StructureSet& structures() const { return m_structures; }

    // [[oak]] variants, or one [oak].
    void parse_structures(const world::ContentFile& f, std::string_view pack) {
        m_path = f.path;
        const toml::parse_result parsed = toml::parse(f.text, f.path);
        if (!parsed) {
            m_errors->push_back(std::format("{}:{}: TOML syntax error: {}", f.path,
                                            parsed.error().source().begin.line,
                                            parsed.error().description()));
            return;
        }
        for (const auto& [key, node] : parsed.table()) {
            std::vector<const toml::table*> variants;
            if (const toml::array* arr = node.as_array()) {
                for (const toml::node& v : *arr) {
                    variants.push_back(v.as_table());
                }
            } else {
                variants.push_back(node.as_table());
            }
            if (variants.empty() || !world::is_voxel_identifier(key.str()) ||
                std::find(variants.begin(), variants.end(), nullptr) != variants.end()) {
                fail(node, std::format("'{}' must be a table or [[tables]] with a name of a-z, 0-9 and _",
                                       key.str()));
                continue;
            }
            const auto [it, fresh] =
                m_structures.try_emplace(std::string(pack) + ":" + std::string(key.str()));
            if (!fresh) {
                fail(node, std::format("structure '{}' is defined twice", it->first));
                continue;
            }
            for (const toml::table* v : variants) {
                Structure s;
                (void)table(*v, key.str(), {"foot", "blocks", "soft"});
                s.foot = integer(*v, "foot", 1, 8, 1);
                runs(*v, "blocks", &s.blocks);
                runs(*v, "soft", &s.soft);
                it->second.push_back(std::move(s));
            }
        }
    }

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
            out->push_back(std::move(terrain));
        }
    }

    // After all files: biomes shared by name, then the fingerprints.
    void finish(std::vector<Terrain>* out) {
        for (const Shared& s : m_shared) {
            const auto find = [&](const std::string& name) {
                return std::find_if(out->begin(), out->end(),
                                    [&](const Terrain& t) { return t.name == name; });
            };
            const auto from = find(s.from), to = find(s.to);
            const bool own = std::none_of(m_shared.begin(), m_shared.end(),
                                          [&](const Shared& o) { return o.to == s.from; });
            if (from == out->end() || from->biomes.empty() || !own) {
                m_errors->push_back(s.where + "'biomes' names no terrain with its own biomes");
                continue;
            }
            to->biomes = from->biomes;
            to->structures = from->structures;
        }
        for (Terrain& t : *out) {
            for (Terrain::Site& s : t.sites) {
                for (const std::string& name : s.biome_names) {
                    const auto it = std::ranges::find(t.biomes, name, &Terrain::Biome::name);
                    if (it == t.biomes.end()) {
                        m_errors->push_back(
                            std::format("site '{}' of '{}': unknown biome '{}'", s.name, t.name, name));
                        continue;
                    }
                    s.biomes.push_back(static_cast<i32>(it - t.biomes.begin()));
                }
            }
            if (!t.sites.empty()) {
                if (!m_turns) {
                    m_turns = std::make_shared<const world::StateTurns>(m_registry);
                }
                t.turns = m_turns;
                t.site_cache = std::make_shared<SiteCache>();
            }
            t.fingerprint = fingerprint(t);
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

    // { "core:log[axis=y]" = [x, y, z, length, ...] }
    void runs(const toml::table& t, std::string_view key, std::vector<Structure::Run>* out) {
        const toml::node* n = t.get(key);
        const toml::table* states = n ? n->as_table() : nullptr;
        if (n && !states) {
            fail(*n, std::format("'{}' expects {{ \"state\" = [x, y, z, length, ...] }}", key));
        }
        if (!states) {
            return;
        }
        for (const auto& [name, node] : *states) {
            VoxelState s = world::kAir;
            std::string error;
            if (!m_registry.find_state(name.str(), &s, &error)) {
                fail(node, error);
                continue;
            }
            const toml::array* arr = node.as_array();
            bool ok = arr && !arr->empty() && arr->size() % 4 == 0;
            for (usize i = 0; ok && i < arr->size(); i += 4) {
                i64 v[4];
                for (usize k = 0; k < 4; ++k) {
                    v[k] = (*arr)[i + k].value_exact<i64>().value_or(INT32_MIN);
                }
                constexpr i64 r = kStructureReach;
                ok = v[0] >= -r && v[3] >= 1 && v[3] <= 2 * r + 1 && v[0] + v[3] - 1 <= r && v[1] >= -r &&
                     v[1] < kStructureHeight && v[2] >= -r && v[2] <= r;
                if (ok) {
                    out->push_back({static_cast<i8>(v[0]), static_cast<i8>(v[1]), static_cast<i8>(v[2]),
                                    static_cast<u8>(v[3]), s});
                }
            }
            if (!ok) {
                fail(node, std::format("'{}' expects [x, y, z, length, ...] with x and z in -{}..{} and y in "
                                       "-{}..{}",
                                       name.str(), kStructureReach, kStructureReach, kStructureReach,
                                       kStructureHeight - 1));
            }
        }
    }

    // Calls `each` for the tables of an optional array.
    template <class F>
    void tables(const toml::table& root, std::string_view key,
                std::initializer_list<std::string_view> allowed, F&& each) {
        const toml::node* n = root.get(key);
        const toml::array* arr = n ? n->as_array() : nullptr;
        if (n && !arr) {
            fail(*n, std::format("'{}' expects an array of tables", key));
        }
        for (usize i = 0; arr && i < arr->size(); ++i) {
            if (const toml::table* t = table((*arr)[i], key, allowed)) {
                each(*t);
            }
        }
    }

    void biome(const toml::table& t, Terrain* out) {
        Terrain::Biome b;
        const auto name = t["name"].value_exact<std::string>();
        if (!name || !world::is_voxel_identifier(*name)) {
            fail(t, "'name' of a biome expects a-z, 0-9 and _");
        }
        b.name = name.value_or(std::string());
        const toml::array* climate = t["climate"].as_array();
        i64 c[2] = {-1000, -1000};
        for (usize i = 0; climate && climate->size() == 2 && i < 2; ++i) {
            c[i] = (*climate)[i].value_exact<i64>().value_or(-1000);
        }
        if (std::min(c[0], c[1]) < -100 || std::max(c[0], c[1]) > 100) {
            fail(t, "'climate' expects [temperature, moisture] in -100..100");
        }
        if (const toml::node* n = t.get("falls")) {
            const std::string falls = n->value_or(std::string());
            b.falls = falls == "none" ? 0 : falls == "snow" ? 2 : 1;
            if (falls != "none" && falls != "rain" && falls != "snow") {
                fail(*n, "'falls' expects \"none\", \"rain\" or \"snow\"");
            }
        }
        b.temperature = static_cast<i32>(c[0]) * kOne / 100;
        b.moisture = static_cast<i32>(c[1]) * kOne / 100;
        b.min_y = -100000;
        b.max_y = 100000;
        if (t.get("height")) {
            range(t, "height", -100000, 100000, &b.min_y, &b.max_y);
        }
        layers(t, &b.surface);
        if (t.get("cliff")) {
            b.cliff = state(t, "cliff");
        }
        tables(t, "patches", {"state", "scale", "from"}, [&](const toml::table& p) {
            b.patches.push_back({state(p, "state"), integer(p, "scale", 2, 4096, 24),
                                 integer(p, "from", -100, 100, 20) * kOne / 100});
        });
        u32 sum = 0;
        tables(t, "plants", {"structures", "chance"}, [&](const toml::table& p) {
            Terrain::Plant plant{static_cast<u32>(out->structures.size()), 0,
                                 static_cast<u32>(integer(p, "chance", 1, 1000, std::nullopt))};
            sum += plant.chance;
            const toml::array* names = p["structures"].as_array();
            for (usize i = 0; names && i < names->size(); ++i) {
                const auto it = m_structures.find((*names)[i].value_or(std::string()));
                if (it == m_structures.end()) {
                    fail((*names)[i], std::format("unknown structure '{}' (<pack>/structures/*.toml)",
                                                  (*names)[i].value_or(std::string())));
                    continue;
                }
                out->structures.insert(out->structures.end(), it->second.begin(), it->second.end());
            }
            plant.count = static_cast<u32>(out->structures.size()) - plant.first;
            if (!names || names->empty()) {
                fail(p, "'structures' expects a list of names");
            }
            b.plants.push_back(plant);
        });
        if (sum > 1000) {
            fail(t, "the chances of 'plants' are more than 1000 together");
        }
        tables(t, "cover", {"state", "top", "chance", "clumps"}, [&](const toml::table& p) {
            b.cover.push_back({state(p, "state"), p.get("top") ? state(p, "top") : world::kAir,
                               static_cast<u32>(integer(p, "chance", 1, 1000, std::nullopt)),
                               p.get("clumps") ? integer(p, "clumps", 2, 4096, std::nullopt) : 0});
        });
        out->biomes.push_back(std::move(b));
    }

    void pieces(const toml::table& t, std::string_view key, Terrain::Site::Pieces* out) {
        const toml::node* n = t.get(key);
        const toml::array* names = n ? n->as_array() : nullptr;
        if (n && (!names || names->empty() || names->size() > 64)) {
            fail(*n, std::format("'{}' expects a list of 1..64 names of blueprints", key));
            return;
        }
        for (usize i = 0; names && i < names->size(); ++i) {
            const std::string name = (*names)[i].value_or(std::string());
            const auto it = m_blueprints ? m_blueprints->find(name) : world::BlueprintSet::const_iterator{};
            if (!m_blueprints || it == m_blueprints->end()) {
                fail((*names)[i], std::format("unknown blueprint '{}' (<pack>/blueprints/*.toml)", name));
                continue;
            }
            out->push_back(it->second);
        }
    }

    void site(const toml::table& t, Terrain* out) {
        Terrain::Site s;
        s.name = t["name"].value_or(std::string());
        if (!world::is_voxel_identifier(s.name) ||
            std::ranges::find(out->sites, s.name, &Terrain::Site::name) != out->sites.end()) {
            fail(t, "'name' of a site expects a-z, 0-9 and _, each once");
        }
        s.grid = integer(t, "grid", 32, 4096, 256);
        s.chance = static_cast<u32>(integer(t, "chance", 1, 1000, 500));
        const toml::array* biomes = t["biomes"].as_array();
        for (usize i = 0; biomes && i < biomes->size(); ++i) {
            s.biome_names.push_back((*biomes)[i].value_or(std::string()));
        }
        if (t.get("biomes") && s.biome_names.empty()) {
            fail(t, "'biomes' expects a list of names");
        }
        const usize before = m_errors->size();
        pieces(t, "blueprints", &s.blueprints);
        pieces(t, "rooms", &s.rooms);
        pieces(t, "last", &s.last);
        if (m_errors->size() != before) {
            return;
        }
        if (s.blueprints.empty()) {
            fail(t, "'blueprints' expects a list of names: one of them is the building or the entrance");
            return;
        }
        if (t.get("y")) {
            s.ground = false;
            range(t, "y", -100000, 100000, &s.min_y, &s.max_y);
        }
        s.slope = integer(t, "slope", 0, 64, 4);
        if (t.get("foundation")) {
            s.foundation = state(t, "foundation");
        }
        i32 widest = 0;
        for (const auto& b : s.blueprints) {
            widest = std::max({widest, b->size.x, b->size.z});
        }
        if (s.rooms.empty()) {
            if (!s.last.empty() || t.get("count") || t.get("reach")) {
                fail(t, "'last', 'count' and 'reach' go with 'rooms'");
            }
            if (widest > s.grid) {
                fail(t, std::format("'grid' must be at least {}: a site lies inside its cell", widest));
            }
        } else {
            range(t, "count", 1, 128, &s.count_min, &s.count_max);
            s.reach = integer(t, "reach", 8, 512, std::nullopt);
            if (2 * s.reach > s.grid || widest > 2 * s.reach) {
                fail(t, std::format("'reach' must be {}..{}: half the entrance to half of 'grid'",
                                    (widest + 1) / 2, s.grid / 2));
            }
        }
        out->sites.push_back(std::move(s));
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
        if (!table(root, out->name,
                   {"height", "mountains", "surface", "peaks", "cliffs", "rock", "fluid", "caves", "veins",
                    "climate", "grid", "biomes", "sites"})) {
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
            if (const toml::table* t =
                    table(*n, "caves", {"scale", "width", "halls", "clefts", "floor", "ceiling"})) {
                out->cave_scale = integer(*t, "scale", 8, 1024, 48);
                out->cave_width = integer(*t, "width", 1, 50, 8) * kOne / 100;
                if (const toml::node* m = t->get("halls")) {
                    if (const toml::table* c = table(*m, "halls", {"scale", "from", "y"})) {
                        out->halls.scale = integer(*c, "scale", 8, 1024, 128);
                        out->halls.from = integer(*c, "from", 0, 100, 35) * kOne / 100;
                        range(*c, "y", -100000, 100000, &out->halls.min_y, &out->halls.max_y);
                    }
                }
                if (const toml::node* m = t->get("clefts")) {
                    if (const toml::table* c = table(*m, "clefts", {"scale", "width", "from", "y"})) {
                        out->clefts.scale = integer(*c, "scale", 8, 4096, 200);
                        out->clefts.width = integer(*c, "width", 1, 50, 2) * kOne / 100;
                        out->clefts.from = integer(*c, "from", -100, 100, 10) * kOne / 100;
                        range(*c, "y", -100000, 100000, &out->clefts.min_y, &out->clefts.max_y);
                    }
                }
                for (const auto& [key, list] :
                     {std::pair{"floor", &out->cave_floor}, std::pair{"ceiling", &out->cave_ceiling}}) {
                    tables(*t, key, {"state", "chance", "clumps"}, [&, list = list](const toml::table& p) {
                        list->push_back({state(p, "state"), world::kAir,
                                         static_cast<u32>(integer(p, "chance", 1, 1000, std::nullopt)),
                                         p.get("clumps") ? integer(p, "clumps", 2, 4096, std::nullopt) : 0});
                    });
                }
            }
        }
        if (const toml::node* n = root.get("climate")) {
            if (const toml::table* t = table(*n, "climate", {"scale"})) {
                out->climate_scale = integer(*t, "scale", 64, 65536, 512);
            }
        }
        out->grid = integer(root, "grid", 3, 32, 6);
        if (const toml::node* n = root.get("biomes"); n && n->is_string()) {
            m_shared.push_back({std::format("{}:{}: ", m_path, n->source().begin.line), out->name,
                                n->value_or(std::string())});
        } else {
            tables(root, "biomes",
                   {"name", "climate", "height", "surface", "cliff", "patches", "plants", "cover", "falls"},
                   [&](const toml::table& t) { biome(t, out); });
        }
        tables(root, "sites",
               {"name", "grid", "chance", "biomes", "blueprints", "rooms", "last", "count", "reach", "y",
                "slope", "foundation"},
               [&](const toml::table& t) { site(t, out); });
        if (const toml::node* n = root.get("veins")) {
            const toml::array* arr = n->as_array();
            if (!arr) {
                fail(*n, "'veins' expects an array of tables");
            }
            for (usize i = 0; arr && i < arr->size(); ++i) {
                if (const toml::table* t = table(
                        (*arr)[i], "veins", {"state", "radius", "per_chunk", "y", "chance", "density"})) {
                    Terrain::Vein v{state(*t, "state"), 1, 1, 1, 0, 0};
                    range(*t, "radius", 1, 16, &v.radius_min, &v.radius_max);
                    v.per_chunk = static_cast<u32>(integer(*t, "per_chunk", 1, 16, 1));
                    range(*t, "y", -100000, 100000, &v.min_y, &v.max_y);
                    v.chance = static_cast<u32>(integer(*t, "chance", 1, 100, 100));
                    v.density = static_cast<u32>(integer(*t, "density", 10, 100, 100));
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
        for (const Terrain::Vein& v : t.veins) {
            if (v.chance != 100 || v.density != 100) {
                s += std::format(";w {} {}", v.chance, v.density);
            }
        }
        if (t.halls.scale != 0) {
            s += std::format(";h {} {} {} {}", t.halls.scale, t.halls.from, t.halls.min_y, t.halls.max_y);
        }
        if (t.clefts.scale != 0) {
            s += std::format(";f {} {} {} {} {}", t.clefts.scale, t.clefts.width, t.clefts.from,
                             t.clefts.min_y, t.clefts.max_y);
        }
        for (const auto* list : {&t.cave_floor, &t.cave_ceiling}) {
            for (const Terrain::Cover& c : *list) {
                s += std::format(";{} {} {} {}", list == &t.cave_floor ? "u" : "o",
                                 m_registry.state_name(c.state), c.chance, c.clumps);
            }
        }
        if (t.mountain_amplitude != 0) {
            s += std::format(";m {} {} {}", t.mountain_amplitude, t.mountain_scale, t.mountain_from);
        }
        for (const Terrain::Layer& l : t.peak) {
            s += std::format(";p {} {} {}", t.peak_from, m_registry.state_name(l.state), l.depth);
        }
        if (t.cliff_slope != 0) {
            s += std::format(";c {} {}", m_registry.state_name(t.cliff), t.cliff_slope);
        }
        if (!t.biomes.empty()) {
            s += std::format(";b {} {}", t.climate_scale, t.grid);
        }
        for (const Terrain::Biome& b : t.biomes) {
            s += std::format(";{} {} {} {} {} {}", b.name, b.temperature, b.moisture, b.min_y, b.max_y,
                             m_registry.state_name(b.cliff));
            for (const Terrain::Layer& l : b.surface) {
                s += std::format(";l {} {}", m_registry.state_name(l.state), l.depth);
            }
            for (const Terrain::Patch& p : b.patches) {
                s += std::format(";a {} {} {}", m_registry.state_name(p.state), p.scale, p.from);
            }
            for (const Terrain::Plant& p : b.plants) {
                s += std::format(";t {} {} {}", p.first, p.count, p.chance);
            }
            for (const Terrain::Cover& c : b.cover) {
                s += std::format(";g {} {} {} {}", m_registry.state_name(c.state),
                                 m_registry.state_name(c.top), c.chance, c.clumps);
            }
        }
        for (const Structure& x : t.structures) {
            s += std::format(";s {}", x.foot);
            for (const auto* list : {&x.blocks, &x.soft}) {
                s += '|';
                for (const Structure::Run& r : *list) {
                    s += std::format("{} {} {} {} {},", r.x, r.y, r.z, r.length,
                                     m_registry.state_name(r.state));
                }
            }
        }
        for (const Terrain::Site& x : t.sites) {
            s += std::format(";site {} {} {} {} {} {} {} {} {} {} {}", x.name, x.grid, x.chance, x.count_min,
                             x.count_max, x.reach, x.ground, x.min_y, x.max_y, x.slope,
                             m_registry.state_name(x.foundation));
            for (const std::string& b : x.biome_names) {
                s += ' ' + b;
            }
            for (const auto* list : {&x.blueprints, &x.rooms, &x.last}) {
                s += '|';
                for (const auto& b : *list) {
                    s += world::blueprint_text(*b, m_registry);
                }
            }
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
    struct Shared {
        std::string where, to, from;
    };
    std::vector<Shared> m_shared;
    StructureSet m_structures; // variants by name
    const world::BlueprintSet* m_blueprints;
    std::shared_ptr<const world::StateTurns> m_turns; // shared by the terrains with sites
};

// ---- stages ----

// Temperature and moisture on a coarse lattice at multiples of kClimateStep, interpolated: every chunk
// gets the same value for a column.
struct Climate {
    i32 x0 = 0, z0 = 0, side = 0;
    std::array<i32, kClimateSamples * kClimateSamples> value[2];

    void sample(const Terrain& t, u64 seed, i32 x, i32 z, i32 samples) {
        x0 = floor_div(x, kClimateStep) * kClimateStep;
        z0 = floor_div(z, kClimateStep) * kClimateStep;
        side = samples;
        const u64 salts[2] = {mix(seed ^ kTemperatureSalt), mix(seed ^ kMoistureSalt)};
        for (int f = 0; f < 2; ++f) {
            for (i32 i = 0; i < side * side; ++i) {
                value[f][static_cast<usize>(i)] = fractal2(salts[f], x0 + i % side * kClimateStep,
                                                           z0 + i / side * kClimateStep, t.climate_scale, 3);
            }
        }
    }
    i32 at(int f, i32 x, i32 z) const {
        const i32 dx = x - x0, dz = z - z0;
        const i32 cx = std::min(dx / kClimateStep, side - 2), cz = std::min(dz / kClimateStep, side - 2);
        const i32 fx = dx - cx * kClimateStep, fz = dz - cz * kClimateStep;
        const i32* v = value[f].data() + cx + cz * side;
        return ((v[0] * (kClimateStep - fx) + v[1] * fx) * (kClimateStep - fz) +
                (v[side] * (kClimateStep - fx) + v[side + 1] * fx) * fz) /
               (kClimateStep * kClimateStep);
    }
};

i32 biome_in(const Terrain& t, u64 seed, i32 temperature, i32 moisture, i32 x, i32 z, i32 height) {
    const i32 n = noise2(mix(seed ^ kBorderSalt), x, z, 12); // an uneven border
    const i32 y = height + (n * 5 >> 16);
    const i64 warm = temperature + n / 24, wet = moisture - n / 24;
    i32 best = -1;
    i64 nearest = INT64_MAX;
    for (usize i = 0; i < t.biomes.size(); ++i) {
        const Terrain::Biome& b = t.biomes[i];
        const i64 dt = warm - b.temperature, dm = wet - b.moisture, d = dt * dt + dm * dm;
        if (d < nearest && y >= b.min_y && y < b.max_y) {
            nearest = d;
            best = static_cast<i32>(i);
        }
    }
    return best;
}

i32 biome_of(const Terrain& t, u64 seed, const Climate& c, i32 x, i32 z, i32 height) {
    return biome_in(t, seed, c.at(0, x, z), c.at(1, x, z), x, z, height);
}

// What the ground shows on top: the same choice as layers() makes.
VoxelState ground_state(const Terrain& t, u64 seed, i32 x, i32 z, i32 h, i32 id, bool steep) {
    const std::vector<Terrain::Layer>* surface = &t.surface;
    if (!t.peak.empty() && h > t.peak_from - 8 &&
        h + (noise2(mix(seed ^ kPeakSalt), x, z, 12) * 8 >> 16) > t.peak_from) {
        surface = &t.peak;
    }
    VoxelState cliff = t.cliff, top = world::kAir;
    if (id >= 0) {
        const Terrain::Biome& biome = t.biomes[static_cast<usize>(id)];
        surface = biome.surface.empty() ? surface : &biome.surface;
        cliff = biome.cliff != world::kAir ? biome.cliff : cliff;
        for (usize i = 0; i < biome.patches.size() && top == world::kAir; ++i) {
            const Terrain::Patch& p = biome.patches[i];
            if (noise2(mix(seed ^ (kPatchSalt + i)), x, z, p.scale) > p.from) {
                top = p.state;
            }
        }
    }
    return steep && cliff != world::kAir ? cliff
           : top != world::kAir          ? top
           : surface->empty()            ? t.rock
                                         : surface->front().state;
}

std::vector<world::FarQuad> shape_from_afar(const Structure& s, i32 m);

// Small things are left out: nobody sees a boulder from half a kilometre.
void look_from_afar(Structure* s) {
    constexpr i32 kTall = 4;
    std::map<std::pair<i32, i32>, std::pair<i32, VoxelState>> columns; // x, z: height, what is on top
    for (const auto part : {&Structure::blocks, &Structure::soft}) {
        for (const Structure::Run& r : s->*part) {
            for (i32 i = 0; i < r.length; ++i) {
                auto& top = columns[{r.x + i, r.z}];
                if (r.y + 1 > top.first) {
                    top = {r.y + 1, r.state};
                }
            }
        }
    }
    std::map<VoxelState, i32> states;
    i32 sum = 0;
    for (const auto& [at, top] : columns) {
        if (top.first >= kTall) {
            ++s->area;
            sum += top.first;
            ++states[top.second];
        }
    }
    s->height = s->area != 0 ? sum / s->area : 0;
    if (s->area != 0) {
        s->shape[0] = shape_from_afar(*s, 2);
        s->shape[1] = shape_from_afar(*s, 4);
    }
    i32 most = 0;
    for (const auto& [state, count] : states) {
        if (count > most) {
            most = count;
            s->top = state;
        }
    }
}

// The shape of a structure in cells of `m` voxels, faces joined where the colour is the same.
std::vector<world::FarQuad> shape_from_afar(const Structure& s, i32 m) {
    const i32 wide = 2 * kStructureReach / m + 1, high = kStructureHeight / m;
    // From above one sees other voxels than from aside: snow lies on the needles.
    struct Counts {
        std::map<VoxelState, i32> top, under;
        i32 sum = 0;
    };
    std::vector<Counts> counts(static_cast<usize>(wide * wide * high));
    const auto at = [&](i32 x, i32 y, i32 z) { return static_cast<usize>(x + wide * (z + wide * y)); };
    i32 foot[4] = {INT32_MAX, INT32_MIN, INT32_MAX, INT32_MIN}; // of the trunk
    VoxelState bark = world::kAir;
    std::map<std::array<i32, 3>, VoxelState> voxels;
    for (const auto part : {&Structure::blocks, &Structure::soft}) {
        for (const Structure::Run& r : s.*part) {
            for (i32 i = 0; i < r.length && r.y >= 0 && r.y < kStructureHeight; ++i) {
                const i32 x = r.x + i;
                voxels.try_emplace({x, r.y, r.z}, r.state);
                if (r.y == 1 && part == &Structure::blocks) {
                    foot[0] = std::min(foot[0], x), foot[1] = std::max(foot[1], x + 1);
                    foot[2] = std::min(foot[2], i32{r.z}), foot[3] = std::max(foot[3], r.z + 1);
                    bark = r.state;
                }
            }
        }
    }
    for (const auto& [p, state] : voxels) {
        Counts& c = counts[at((p[0] + kStructureReach) / m, p[1] / m, (p[2] + kStructureReach) / m)];
        ++(voxels.contains({p[0], p[1] + 1, p[2]}) ? c.under : c.top)[state];
        ++c.sum;
    }
    struct Look {
        VoxelState top = world::kAir, side = world::kAir;
    };
    std::vector<Look> cells(counts.size());
    i32 lowest = high;
    const auto most = [](const std::map<VoxelState, i32>& of) {
        return std::max_element(of.begin(), of.end(),
                                [](const auto& x, const auto& y) { return x.second < y.second; })
            ->first;
    };
    for (i32 y = 0; y < high; ++y) {
        for (i32 i = 0; i < wide * wide; ++i) {
            const Counts& c = counts[at(i, y, 0)];
            if (c.sum * 4 >= m * m * m) {
                cells[at(i, y, 0)] = {most(c.top.empty() ? c.under : c.top),
                                      most(c.under.empty() ? c.top : c.under)};
                lowest = std::min(lowest, y);
            }
        }
    }
    std::vector<world::FarQuad> out;
    if (lowest == high) {
        return out;
    }
    const auto solid = [&](i32 x, i32 y, i32 z) {
        return x >= 0 && y >= 0 && z >= 0 && x < wide && y < high && z < wide ? cells[at(x, y, z)] : Look{};
    };
    // Along each face: n is the normal, a and b the sides of a quad. Nobody looks from below.
    for (const u8 face : {u8{0}, u8{1}, u8{2}, u8{4}, u8{5}}) {
        const i32 axis = face >> 1, step = (face & 1) == 0 ? 1 : -1;
        const i32 na = axis == 0 ? high : wide, nb = axis == 2 ? high : wide, nn = axis == 1 ? high : wide;
        for (i32 n = 0; n < nn; ++n) {
            const auto shown = [&](i32 a, i32 b) {
                const IVec3 p = axis == 0 ? IVec3{n, a, b} : axis == 1 ? IVec3{a, n, b} : IVec3{a, b, n};
                const Look v = solid(p.x, p.y, p.z);
                const Look front = solid(p.x + (axis == 0 ? step : 0), p.y + (axis == 1 ? step : 0),
                                         p.z + (axis == 2 ? step : 0));
                return front.side != world::kAir ? world::kAir : axis == 1 ? v.top : v.side;
            };
            std::vector<u8> used(static_cast<usize>(na * nb), 0);
            const auto fits = [&](i32 a, i32 b, VoxelState v) {
                return a < na && b < nb && used[static_cast<usize>(a + b * na)] == 0 && shown(a, b) == v;
            };
            for (i32 b = 0; b < nb; ++b) {
                for (i32 a = 0; a < na; ++a) {
                    const VoxelState v = shown(a, b);
                    if (v == world::kAir || !fits(a, b, v)) {
                        continue;
                    }
                    i32 w = 1, l = 1;
                    while (fits(a + w, b, v)) {
                        ++w;
                    }
                    const auto row = [&](i32 q) {
                        for (i32 i = 0; i < w; ++i) {
                            if (!fits(a + i, q, v)) {
                                return false;
                            }
                        }
                        return true;
                    };
                    while (row(b + l)) {
                        ++l;
                    }
                    for (i32 i = 0; i < w * l; ++i) {
                        used[static_cast<usize>(a + i % w + (b + i / w) * na)] = 1;
                    }
                    const i32 plane = n + (step > 0 ? 1 : 0);
                    const IVec3 p = axis == 0   ? IVec3{plane, a, b}
                                    : axis == 1 ? IVec3{a, plane, b}
                                                : IVec3{a, b, plane};
                    out.push_back({static_cast<i8>(p.x * m - kStructureReach), static_cast<i8>(p.y * m),
                                   static_cast<i8>(p.z * m - kStructureReach), face, static_cast<u8>(w * m),
                                   static_cast<u8>(l * m), v});
                }
            }
        }
    }
    if (lowest > 0 && bark != world::kAir) { // the trunk is thinner than a cell: as thick as it is
        const u8 tall = static_cast<u8>((lowest + 1) * m), dx = static_cast<u8>(foot[1] - foot[0]),
                 dz = static_cast<u8>(foot[3] - foot[2]);
        const i8 x0 = static_cast<i8>(foot[0]), x1 = static_cast<i8>(foot[1]), z0 = static_cast<i8>(foot[2]),
                 z1 = static_cast<i8>(foot[3]);
        out.push_back({x1, 0, z0, 0, tall, dz, bark});
        out.push_back({x0, 0, z0, 1, tall, dz, bark});
        out.push_back({x0, 0, z1, 4, dx, tall, bark});
        out.push_back({x0, 0, z0, 5, dx, tall, bark});
    }
    return out;
}

// The woods of a biome as one roof: how much of the ground it hides and how tall it is.
void wood_from_afar(const Terrain& t, Terrain::Biome* biome) {
    f32 tall = 0;
    for (const Terrain::Plant& p : biome->plants) {
        for (u32 k = 0; k < p.count; ++k) {
            const Structure& s = t.structures[p.first + k];
            const f32 a = static_cast<f32>(p.chance) / 1000.0f / static_cast<f32>(p.count) *
                          static_cast<f32>(s.area) / static_cast<f32>(t.grid * t.grid);
            if (a > 0) {
                biome->wood_area += a;
                tall += a * static_cast<f32>(s.height);
                biome->wood.crowns.emplace_back(a, s.top);
            }
        }
    }
    for (auto& [share, state] : biome->wood.crowns) {
        share /= biome->wood_area;
    }
    biome->wood_height = biome->wood_area > 0 ? tall / biome->wood_area : 0;
}

struct Build {
    const Terrain& t;
    u64 seed;
    IVec3 origin;                        // of the chunk, in voxels
    i32 height[kBrickSize * kBrickSize]; // by x | z << 5
    bool steep[kBrickSize * kBrickSize]; // shows the cliff
    i8 biome[kBrickSize * kBrickSize];   // only where the ground is in this chunk or just below; -1: none
    Climate climate;
    u32 values[voxel::kBrickVolume];
    std::vector<SitePtr> sites; // in and around the chunk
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
            VoxelState cliff = t.cliff, top = world::kAir;
            if (const i32 id = b.biome[x | z << 5]; id >= 0) {
                const Terrain::Biome& biome = t.biomes[static_cast<usize>(id)];
                surface = biome.surface.empty() ? surface : &biome.surface;
                cliff = biome.cliff != world::kAir ? biome.cliff : cliff;
                for (usize i = 0; i < biome.patches.size() && top == world::kAir; ++i) {
                    const Terrain::Patch& p = biome.patches[i];
                    if (noise2(mix(b.seed ^ (kPatchSalt + i)), b.origin.x + x, b.origin.z + z, p.scale) >
                        p.from) {
                        top = p.state;
                    }
                }
            }
            for (i32 y = 0; y < kBrickSize; ++y) {
                const i32 wy = b.origin.y + y;
                VoxelState s = t.rock;
                if (wy >= h) {
                    s = wy < t.fluid_level ? t.fluid : world::kAir;
                } else {
                    i32 depth = h - 1 - wy;
                    for (const Terrain::Layer& l : *surface) {
                        if (depth < l.depth) {
                            s = steep ? cliff : top != world::kAir && wy == h - 1 ? top : l.state;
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
                if (b.origin.y + p.y < v.min_y || b.origin.y + p.y >= v.max_y ||
                    (h >> 31) % 100 >= v.chance) {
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
                            if (dx * dx + dy * dy + dz * dz <= r * r && cell == b.t.rock &&
                                (v.density == 100 ||
                                 hash3(salt ^ kScatterSalt, b.origin.x + x, b.origin.y + y, b.origin.z + z) %
                                         100 <
                                     v.density)) {
                                cell = v.state;
                            }
                        }
                    }
                }
            }
        }
    }
}

// The noise of halls at a point of the lattice: a wide one, with a finer one for uneven walls.
i32 hall_noise(const Terrain& t, u64 seed, i32 x, i32 y, i32 z) {
    const u64 salt = mix(seed ^ kHallSalt);
    return noise3(salt, x, 2 * y, z, t.halls.scale) + noise3(salt + 1, x, y, z, kHallFine) / 5;
}

// How far the noise must rise at this height for a hall: more within 24 voxels of the ends.
i32 hall_from(const Terrain& t, i32 y) {
    const i32 inside = std::min(y - t.halls.min_y, t.halls.max_y - 1 - y);
    return inside < 0 ? 2 * kOne : t.halls.from + std::max(0, 24 - inside) * kOne / 48;
}

// Half of the width of a cleft in this column in terms of its noise; 0: none here.
i32 cleft_at(const Terrain& t, u64 seed, i32 x, i32 z, i32* off) {
    const Terrain::Clefts& c = t.clefts;
    const i32 region =
        noise2(mix(seed ^ kCleftSaltB), x + c.scale / 2, z + c.scale / 2, c.scale * 2) - c.from;
    if (region <= 0) {
        return 0;
    }
    *off = std::abs(noise2(mix(seed ^ kCleftSaltA), x, z, c.scale));
    const i32 width = std::min(c.width, region / 4); // narrow at the ends
    return *off < width ? width : 0;
}
// Narrower towards the bottom.
bool cleft_open(const Terrain& t, i32 width, i32 off, i32 y) {
    const i32 up = y - t.clefts.min_y;
    return width > 0 && up >= 0 && y < t.clefts.max_y &&
           off < static_cast<i32>(i64{width} * std::min(up, 32) / 32);
}

// Tunnels run where two noise fields are both near zero.
bool caves(Build& b) {
    const Terrain& t = b.t;
    bool any = false;
    const auto open = [&](i32 x, i32 y, i32 z) {
        const i32 h = b.height[x | z << 5];
        if (b.origin.y + y < (h < t.fluid_level ? h - kSeabed : h)) {
            b.values[voxel::local_index(static_cast<u32>(x), static_cast<u32>(y), static_cast<u32>(z))] =
                world::kAir;
            any = true;
        }
    };
    const bool halls =
        t.halls.scale != 0 && b.origin.y < t.halls.max_y && b.origin.y + kBrickSize > t.halls.min_y;
    i32 rooms[kCaveSamples * kCaveSamples * kCaveSamples];
    if (halls) {
        // As hall_noise.
        const u64 salt = mix(b.seed ^ kHallSalt);
        i32 fine[kCaveSamples * kCaveSamples * kCaveSamples];
        noise3_grid(salt, {b.origin.x, 2 * b.origin.y, b.origin.z}, {kCaveStep, 2 * kCaveStep, kCaveStep},
                    kCaveSamples, t.halls.scale, rooms);
        noise3_grid(salt + 1, {b.origin.x, b.origin.y, b.origin.z}, {kCaveStep, kCaveStep, kCaveStep},
                    kCaveSamples, kHallFine, fine);
        for (usize i = 0; i < std::size(rooms); ++i) {
            rooms[i] += fine[i] / 5;
        }
    }
    if (t.clefts.scale != 0 && b.origin.y < t.clefts.max_y && b.origin.y + kBrickSize > t.clefts.min_y) {
        for (i32 z = 0; z < kBrickSize; ++z) {
            for (i32 x = 0; x < kBrickSize; ++x) {
                i32 off = 0;
                const i32 width = cleft_at(t, b.seed, b.origin.x + x, b.origin.z + z, &off);
                for (i32 y = 0; width > 0 && y < kBrickSize; ++y) {
                    if (cleft_open(t, width, off, b.origin.y + y)) {
                        open(x, y, z);
                    }
                }
            }
        }
    }
    i32 field[2][kCaveSamples * kCaveSamples * kCaveSamples];
    const u64 salts[2] = {mix(b.seed ^ kCaveSaltA), mix(b.seed ^ kCaveSaltB)};
    for (int f = 0; f < 2; ++f) {
        // Gradient noise is 0 at the corners of its cells: shifted, or both fields would meet there and
        // put a cave on every corner of a regular grid.
        const i32 shift = f * t.cave_scale / 2;
        // Twice as dense vertically: tunnels are wider than high.
        noise3_grid(salts[f], {b.origin.x + shift, 2 * b.origin.y + shift, b.origin.z + shift},
                    {kCaveStep, 2 * kCaveStep, kCaveStep}, kCaveSamples, t.cave_scale, field[f]);
    }
    constexpr i32 kRow = kCaveSamples, kLayer = kCaveSamples * kCaveSamples;
    for (i32 y = 0; y < kBrickSize; ++y) {
        const i32 fy = y % kCaveStep, from = halls ? hall_from(t, b.origin.y + y) * 64 : 0;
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
                i32 room = 0, room_step = 0;
                if (halls) {
                    const i32* s = rooms + y / kCaveStep * kLayer + z / kCaveStep * kRow + cx;
                    const auto side = [&](i32 dx) {
                        return (s[dx] * (kCaveStep - fz) + s[dx + kRow] * fz) * (kCaveStep - fy) +
                               (s[dx + kLayer] * (kCaveStep - fz) + s[dx + kLayer + kRow] * fz) * fy;
                    };
                    room = side(0) * kCaveStep;
                    room_step = side(1) - side(0);
                }
                for (i32 i = 0; i < kCaveStep; ++i) {
                    if (halls && room + room_step * i > from) {
                        open(cx * kCaveStep + i, y, z);
                        continue;
                    }
                    if (std::abs(a[0] + d[0] * i) >= limit || std::abs(a[1] + d[1] * i) >= limit) {
                        continue;
                    }
                    open(cx * kCaveStep + i, y, z);
                }
            }
        }
    }
    return any;
}

// The same as caves() for one voxel.
bool in_cave(const Terrain& t, u64 seed, i32 x, i32 y, i32 z) {
    if (t.cave_scale == 0) {
        return false;
    }
    const i32 x0 = floor_div(x, kCaveStep) * kCaveStep, y0 = floor_div(y, kCaveStep) * kCaveStep,
              z0 = floor_div(z, kCaveStep) * kCaveStep;
    const i32 fx = x - x0, fy = y - y0, fz = z - z0;
    const auto field = [&](auto&& noise) { // interpolated as in caves()
        i32 sum = 0;
        for (i32 i = 0; i < 8; ++i) {
            const i32 dx = i & 1, dy = i >> 1 & 1, dz = i >> 2;
            sum += noise(x0 + dx * kCaveStep, y0 + dy * kCaveStep, z0 + dz * kCaveStep) *
                   (dx ? fx : kCaveStep - fx) * (dy ? fy : kCaveStep - fy) * (dz ? fz : kCaveStep - fz);
        }
        return sum;
    };
    const i32 limit = t.cave_width * 64;
    const auto tunnel = [&](u64 salt, i32 shift) {
        return std::abs(field([&, salt = mix(seed ^ salt)](i32 a, i32 b, i32 c) {
                   return noise3(salt, a + shift, 2 * b + shift, c + shift, t.cave_scale);
               })) < limit;
    };
    if (tunnel(kCaveSaltA, 0) && tunnel(kCaveSaltB, t.cave_scale / 2)) {
        return true;
    }
    if (t.halls.scale != 0 && y >= t.halls.min_y && y < t.halls.max_y &&
        field([&](i32 a, i32 b, i32 c) { return hall_noise(t, seed, a, b, c); }) > hall_from(t, y) * 64) {
        return true;
    }
    i32 off = 0;
    return t.clefts.scale != 0 && y >= t.clefts.min_y && y < t.clefts.max_y &&
           cleft_open(t, cleft_at(t, seed, x, z, &off), off, y);
}

// What grows on the floor of caves and hangs from their ceiling, a few voxels under the surface and deeper.
void cave_cover(Build& b) {
    const Terrain& t = b.t;
    constexpr i32 kUnder = 4;
    const auto grown = [&t](u32 state) {
        const auto is = [state](const Terrain::Cover& c) { return c.state == state; };
        return std::any_of(t.cave_floor.begin(), t.cave_floor.end(), is) ||
               std::any_of(t.cave_ceiling.begin(), t.cave_ceiling.end(), is);
    };
    for (const bool up : {false, true}) {
        const std::vector<Terrain::Cover>& list = up ? t.cave_ceiling : t.cave_floor;
        const u64 salt = mix(b.seed ^ (up ? kCeilingSalt : kFloorSalt));
        u32 sum = 0;
        for (const Terrain::Cover& c : list) {
            sum += c.chance;
        }
        constexpr i32 kLayer = kBrickSize * kBrickSize;
        const i32 side = up ? 1 : -1, border = up ? kBrickSize - 1 : 0;
        for (i32 i = 0; sum != 0 && i < static_cast<i32>(voxel::kBrickVolume); ++i) {
            if (b.values[i] != world::kAir) {
                continue;
            }
            // Only rock and earth hold it, not what this pass has put there. Most cells end here: the noise
            // is asked only over the border.
            const i32 x = i % kBrickSize, z = i / kBrickSize % kBrickSize, y = i / kLayer;
            const bool inside = y != border;
            if (inside) {
                const u32 holds = b.values[i + side * kLayer];
                if (holds == world::kAir || grown(holds)) {
                    continue;
                }
            }
            const i32 wx = b.origin.x + x, wy = b.origin.y + y, wz = b.origin.z + z;
            if (wy >= b.height[x | z << 5] - kUnder) {
                continue;
            }
            u32 roll = static_cast<u32>(hash3(salt, wx, wy, wz) % 1000);
            if (roll >= sum || (!inside && in_cave(t, b.seed, wx, wy + side, wz))) {
                continue;
            }
            for (usize k = 0; k < list.size(); ++k) {
                const Terrain::Cover& c = list[k];
                if (roll >= c.chance) {
                    roll -= c.chance;
                } else {
                    if (c.clumps == 0 || noise2(mix(salt ^ (kClumpSalt + k)), wx, wz, c.clumps) > 0) {
                        b.values[i] = c.state;
                    }
                    break;
                }
            }
        }
    }
}

// Trees and boulders. Like veins: every chunk finds the ones that reach into it, in the same order, and
// draws its part. True if something was drawn.
bool plants(Build& b) {
    const Terrain& t = b.t;
    if (t.structures.empty()) {
        return false;
    }
    u32 most = 0;
    for (const Terrain::Biome& biome : t.biomes) {
        u32 sum = 0;
        for (const Terrain::Plant& p : biome.plants) {
            sum += p.chance;
        }
        most = std::max(most, sum);
    }
    struct Placed {
        const Structure* what;
        IVec3 at; // local to this chunk
    };
    std::array<Placed, 512> placed; // a cell is 3 voxels at least: (64 / 3 + 2)^2
    usize count = 0;
    const u64 salt = mix(b.seed ^ kPlantSalt);
    constexpr i32 kFar = kBrickSize - 1 + kStructureReach;
    for (i32 cz = floor_div(b.origin.z - kStructureReach, t.grid); cz * t.grid <= b.origin.z + kFar; ++cz) {
        for (i32 cx = floor_div(b.origin.x - kStructureReach, t.grid); cx * t.grid <= b.origin.x + kFar;
             ++cx) {
            const u64 h = hash3(salt, cx, 0, cz);
            u32 roll = static_cast<u32>(h % 1000);
            if (roll >= most) {
                continue;
            }
            // Not in the last row of the cell: two trunks never touch.
            const u64 room = static_cast<u64>(t.grid - 1);
            const i32 x = cx * t.grid + static_cast<i32>((h >> 16 & 0xFFFF) % room);
            const i32 z = cz * t.grid + static_cast<i32>((h >> 32 & 0xFFFF) % room);
            const i32 lx = x - b.origin.x, lz = z - b.origin.z;
            if (std::min(lx, lz) < -kStructureReach || std::max(lx, lz) > kFar) {
                continue;
            }
            const bool inside = lx >= 0 && lx < kBrickSize && lz >= 0 && lz < kBrickSize;
            const i32 ground = inside ? b.height[lx | lz << 5] : terrain_height(t, b.seed, x, z);
            if (ground + kStructureHeight <= b.origin.y ||
                ground - 2 * kStructureReach >= b.origin.y + kBrickSize) {
                continue;
            }
            const i32 id = biome_of(t, b.seed, b.climate, x, z, ground);
            if (id < 0 || site_covers(t, b.sites, x, z)) {
                continue;
            }
            const Structure* what = nullptr;
            for (const Terrain::Plant& p : t.biomes[static_cast<usize>(id)].plants) {
                if (roll < p.chance) {
                    what = &t.structures[p.first + static_cast<u32>((h >> 48) % p.count)];
                    break;
                }
                roll -= p.chance;
            }
            if (!what) {
                continue;
            }
            const i32 f = what->foot;
            i32 low = ground, high = ground;
            for (const auto& [dx, dz] : {std::pair{f, 0}, {-f, 0}, {0, f}, {0, -f}}) {
                const i32 other = terrain_height(t, b.seed, x + dx, z + dz);
                low = std::min(low, other);
                high = std::max(high, other);
            }
            if (high - low > f + 1 || (t.fluid != world::kAir && low < t.fluid_level) ||
                in_cave(t, b.seed, x, ground - 1, z) || count == placed.size()) {
                continue;
            }
            placed[count++] = {what, {lx, low - b.origin.y, lz}};
        }
    }
    bool drawn = false;
    for (const auto part : {&Structure::blocks, &Structure::soft}) {
        for (usize i = 0; i < count; ++i) {
            const IVec3 at = placed[i].at;
            for (const Structure::Run& r : placed[i].what->*part) {
                const i32 y = at.y + r.y, z = at.z + r.z;
                if (y < 0 || y >= kBrickSize || z < 0 || z >= kBrickSize) {
                    continue;
                }
                const i32 end = std::min(kBrickSize, at.x + r.x + r.length);
                for (i32 x = std::max(0, at.x + r.x); x < end; ++x) {
                    u32& cell = b.values[voxel::local_index(static_cast<u32>(x), static_cast<u32>(y),
                                                            static_cast<u32>(z))];
                    if (cell == world::kAir) {
                        cell = r.state;
                        drawn = true;
                    }
                }
            }
        }
    }
    return drawn;
}

// Grass and flowers on the ground that is still open. True if something was drawn.
bool cover(Build& b) {
    const Terrain& t = b.t;
    const u64 salt = mix(b.seed ^ kCoverSalt);
    bool drawn = false;
    for (i32 z = 0; z < kBrickSize; ++z) {
        for (i32 x = 0; x < kBrickSize; ++x) {
            const i32 id = b.biome[x | z << 5], h = b.height[x | z << 5], y = h - b.origin.y;
            if (id < 0 || y < 0 || y >= kBrickSize || b.steep[x | z << 5]) {
                continue;
            }
            const auto cell = [&](i32 up) -> u32& {
                return b.values[voxel::local_index(static_cast<u32>(x), static_cast<u32>(up),
                                                   static_cast<u32>(z))];
            };
            if (cell(y) != world::kAir) {
                continue;
            }
            const i32 wx = b.origin.x + x, wz = b.origin.z + z;
            u32 roll = static_cast<u32>(hash3(salt, wx, 0, wz) % 1000);
            const std::vector<Terrain::Cover>& list = t.biomes[static_cast<usize>(id)].cover;
            for (usize i = 0; i < list.size(); ++i) {
                const Terrain::Cover& c = list[i];
                if (c.clumps != 0 && noise2(mix(b.seed ^ (kClumpSalt + i)), wx, wz, c.clumps) <= 0) {
                    continue;
                }
                if (roll >= c.chance) {
                    roll -= c.chance;
                    continue;
                }
                // Two voxels are never cut by the border of a chunk: the one above could not know.
                const bool fits = c.top == world::kAir || (y + 1 < kBrickSize && cell(y + 1) == world::kAir);
                if (fits && (y > 0 ? cell(y - 1) != world::kAir : !in_cave(t, b.seed, wx, h - 1, wz))) {
                    cell(y) = c.state;
                    if (c.top != world::kAir) {
                        cell(y + 1) = c.top;
                    }
                    drawn = true;
                }
                break;
            }
        }
    }
    return drawn;
}

} // namespace

i32 biome_at(const Terrain& t, u64 seed, i32 x, i32 z) {
    if (t.biomes.empty()) {
        return -1;
    }
    Climate c;
    c.sample(t, seed, x, z, 2);
    return biome_of(t, seed, c, x, z, terrain_height(t, seed, x, z));
}

bool load_terrains(std::span<const world::ContentPack> packs, const world::VoxelRegistry& registry,
                   std::vector<Terrain>* out, std::vector<std::string>* errors, StructureSet* structures,
                   const world::BlueprintSet* blueprints) {
    const usize before = errors->size();
    std::vector<Terrain> terrains;
    Loader loader(registry, errors, blueprints);
    const auto each_pack = [&](auto&& f) {
        for (const world::ContentPack& p : packs) {
            // The manifest was checked with the voxel types.
            const toml::parse_result manifest = toml::parse(p.manifest.text);
            f(p, manifest ? manifest.table()["name"].value_or(std::string()) : std::string());
        }
    };
    each_pack([&](const world::ContentPack& p, const std::string& pack) {
        for (const world::ContentFile& f : p.structures) {
            loader.parse_structures(f, pack);
        }
    });
    each_pack([&](const world::ContentPack& p, const std::string& pack) {
        for (const world::ContentFile& f : p.worldgen) {
            loader.parse(f, pack, &terrains);
        }
    });
    loader.finish(&terrains);
    for (Terrain& t : terrains) {
        for (Structure& s : t.structures) {
            look_from_afar(&s);
        }
        for (Terrain::Biome& b : t.biomes) {
            wood_from_afar(t, &b);
        }
    }
    if (errors->size() != before) {
        return false;
    }
    std::sort(terrains.begin(), terrains.end(),
              [](const Terrain& a, const Terrain& b) { return a.name < b.name; });
    *out = std::move(terrains);
    if (structures) {
        *structures = loader.structures();
    }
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

void sample_far(const Terrain& t, u64 seed, i32 x0, i32 z0, i32 step, i32 side, world::FarCell* out,
                std::vector<world::FarTree>* trees) {
    VF_PROFILE_SCOPE("far land");
    // A wider square: the slope needs the neighbours.
    constexpr i32 border = 1;
    const i32 wide = side + 2 * border, count = wide * wide;
    const i32 wx = x0 - border * step, wz = z0 - border * step, half = step / 2;
    struct Cell {
        i32 height;
        i32 biome;
    };
    std::vector<Cell> cells(static_cast<usize>(count));
    // The climate changes slowly: sampled wide apart, then interpolated.
    const i32 spacing = std::max(step, 32), lattice = (wide * step) / spacing + 2;
    std::vector<i32> climate[2];
    if (!t.biomes.empty()) {
        const u64 salts[2] = {mix(seed ^ kTemperatureSalt), mix(seed ^ kMoistureSalt)};
        for (int f = 0; f < 2; ++f) {
            climate[f].resize(static_cast<usize>(lattice * lattice));
            for (i32 i = 0; i < lattice * lattice; ++i) {
                climate[f][static_cast<usize>(i)] = fractal2(salts[f], wx + i % lattice * spacing,
                                                             wz + i / lattice * spacing, t.climate_scale, 3);
            }
        }
    }
    const auto climate_at = [&](int f, i32 dx, i32 dz) {
        const i32 cx = dx / spacing, cz = dz / spacing;
        const i64 fx = dx % spacing, fz = dz % spacing;
        const i32* v = climate[f].data() + cx + cz * lattice;
        return static_cast<i32>(((v[0] * (spacing - fx) + v[1] * fx) * (spacing - fz) +
                                 (v[lattice] * (spacing - fx) + v[lattice + 1] * fx) * fz) /
                                (i64{spacing} * spacing));
    };
    for (i32 i = 0; i < count; ++i) {
        const i32 dx = i % wide * step + half, dz = i / wide * step + half;
        Cell& c = cells[static_cast<usize>(i)];
        c = {terrain_height(t, seed, wx + dx, wz + dz), -1};
        if (!t.biomes.empty()) {
            c.biome =
                biome_in(t, seed, climate_at(0, dx, dz), climate_at(1, dx, dz), wx + dx, wz + dz, c.height);
        }
    }
    const u64 salt = mix(seed ^ kPlantSalt);
    if (!t.structures.empty() && step < kFarTrees) { // every tree, as in plants()
        for (i32 cz = floor_div(wz, t.grid); cz * t.grid < wz + wide * step; ++cz) {
            for (i32 cx = floor_div(wx, t.grid); cx * t.grid < wx + wide * step; ++cx) {
                const u64 h = hash3(salt, cx, 0, cz);
                const u64 room = static_cast<u64>(t.grid - 1);
                const i32 x = cx * t.grid + static_cast<i32>((h >> 16 & 0xFFFF) % room) - wx;
                const i32 z = cz * t.grid + static_cast<i32>((h >> 32 & 0xFFFF) % room) - wz;
                if (std::min(x, z) < step || std::max(x, z) >= (wide - 1) * step) {
                    continue;
                }
                const Cell* c = &cells[static_cast<usize>(x / step + z / step * wide)];
                const Cell& at = *c;
                if (at.biome < 0 || (t.fluid != world::kAir && at.height < t.fluid_level)) {
                    continue;
                }
                u32 roll = static_cast<u32>(h % 1000);
                const Structure* what = nullptr;
                for (const Terrain::Plant& p : t.biomes[static_cast<usize>(at.biome)].plants) {
                    if (roll < p.chance) {
                        what = &t.structures[p.first + static_cast<u32>((h >> 48) % p.count)];
                        break;
                    }
                    roll -= p.chance;
                }
                if (!what || what->area == 0) {
                    continue;
                }
                // About level there, as plants() asks.
                const i32 dx = std::abs(c[1].height - c[-1].height),
                          dz = std::abs(c[wide].height - c[-wide].height);
                if (std::max(dx, dz) * what->foot > (what->foot + 1) * step) {
                    continue;
                }
                trees->push_back({wx + x, at.height, wz + z, &what->shape[step <= 4 ? 0 : 1]});
            }
        }
    }
    constexpr f32 kStands = 0.4f; // covered more than that, the cell is as high as its trees
    for (i32 z = 0; z < side; ++z) {
        for (i32 x = 0; x < side; ++x) {
            const Cell* c = &cells[static_cast<usize>(x + border + (z + border) * wide)];
            world::FarCell& o = out[x + z * side];
            const i64 dx = c[1].height - c[-1].height, dz = c[wide].height - c[-wide].height;
            const i64 limit = 2 * i64{step} * t.cliff_slope;
            const bool steep = t.cliff_slope > 0 && (dx * dx + dz * dz) * kOne * kOne > limit * limit;
            o = {c->height, 0, 0, world::kAir, world::kAir};
            if (t.fluid != world::kAir && c->height < t.fluid_level) {
                o.ground = t.fluid_level;
                o.state = t.fluid;
                continue;
            }
            o.state =
                ground_state(t, seed, x0 + x * step + half, z0 + z * step + half, c->height, c->biome, steep);
            if (step < kFarTrees || steep || c->biome < 0) {
                continue;
            }
            const Terrain::Biome& biome = t.biomes[static_cast<usize>(c->biome)];
            if (biome.wood_area <= 0) {
                continue;
            }
            const u64 h = hash3(salt, x0 + x * step, 1, z0 + z * step);
            const f32 uneven = static_cast<f32>(h >> 40 & 255) / 255.0f;
            o.wood = &biome.wood;
            o.crown = biome.wood.crowns[(h & 0xFFFF) % biome.wood.crowns.size()].second;
            o.cover = static_cast<u16>(std::min(1.0f, biome.wood_area * 1.3f) * 255.0f);
            if (biome.wood_area >= kStands) { // a wood: the whole cell is as high as its trees
                o.tall = static_cast<u16>(std::min(biome.wood_height * (0.8f + 0.2f * uneven), 255.0f));
            }
        }
    }
}

// The lowest y that the surface, its layers and the roots of structures can reach anywhere.
i32 surface_bottom(const Terrain& t) {
    const auto depth = [](const std::vector<Terrain::Layer>& layers) {
        i32 sum = 0;
        for (const Terrain::Layer& l : layers) {
            sum += l.depth;
        }
        return sum;
    };
    i32 deepest = std::max(depth(t.surface), depth(t.peak));
    for (const Terrain::Biome& biome : t.biomes) {
        deepest = std::max(deepest, depth(biome.surface));
    }
    return t.base - t.amplitude - 1 - std::max(deepest + kSeabed, 2 * kStructureReach);
}

namespace {

// The land without its sites. False: nothing but air.
bool land(Build* b) {
    const Terrain& t = b->t;
    const u64 seed = b->seed;
    const i32 bottom = b->origin.y;
    const bool alive = !t.biomes.empty();
    if (bottom >= t.base + t.amplitude + t.mountain_amplitude + (alive ? kStructureHeight : 0) &&
        (t.fluid == world::kAir || bottom >= t.fluid_level)) {
        return false; // above everything
    }
    if (const i32 lowest = surface_bottom(t); bottom + kBrickSize <= lowest) { // rock all through
        std::fill(std::begin(b->height), std::end(b->height), lowest + kSeabed);
        std::fill(std::begin(b->values), std::end(b->values), t.rock);
        veins(*b);
        if (t.cave_scale > 0 && caves(*b)) {
            cave_cover(*b);
        }
        return true;
    }
    i32 highest = INT32_MIN;
    for (i32 z = 0; z < kBrickSize; ++z) {
        for (i32 x = 0; x < kBrickSize; ++x) {
            b->height[x | z << 5] = terrain_height(t, seed, b->origin.x + x, b->origin.z + z);
            highest = std::max(highest, b->height[x | z << 5]);
        }
    }
    const bool open = bottom >= highest && (t.fluid == world::kAir || bottom >= t.fluid_level);
    if (open && !alive) {
        return false;
    }
    if (alive) {
        b->climate.sample(t, seed, b->origin.x - kStructureReach, b->origin.z - kStructureReach,
                          kClimateSamples);
        i32 deepest = 0; // the thickest surface
        for (const Terrain::Biome& biome : t.biomes) {
            i32 depth = 0;
            for (const Terrain::Layer& l : biome.surface) {
                depth += l.depth;
            }
            deepest = std::max(deepest, depth);
        }
        for (i32 i = 0; i < kBrickSize * kBrickSize; ++i) {
            const i32 h = b->height[i];
            b->biome[i] = static_cast<i8>(
                bottom <= h && bottom + kBrickSize > h - deepest
                    ? biome_of(t, seed, b->climate, b->origin.x + (i & 31), b->origin.z + (i >> 5), h)
                    : -1);
        }
    } else {
        std::fill(std::begin(b->biome), std::end(b->biome), static_cast<i8>(-1));
    }
    if (t.cliff_slope > 0 && (bottom < highest || (alive && bottom == highest))) {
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
    if (!open) { // else all is air already
        layers(*b);
    }
    if (bottom < highest) {
        veins(*b);
        if (t.cave_scale > 0) {
            if (caves(*b)) {
                cave_cover(*b);
            }
        }
    }
    if (alive) {
        const bool planted = plants(*b);
        if (!cover(*b) && !planted && open) {
            return false;
        }
    }
    return true;
}

} // namespace

std::unique_ptr<world::Chunk> generate_chunk(const Terrain& t, u64 seed,
                                             const world::ChannelRegistry& channels, IVec3 chunk) {
    VF_PROFILE_SCOPE("generate chunk");
    auto out = std::make_unique<world::Chunk>(chunk);
    const auto b = std::unique_ptr<Build>(new Build{
        t, seed, {chunk.x * kBrickSize, chunk.y * kBrickSize, chunk.z * kBrickSize}, {}, {}, {}, {}, {}, {}});
    if (!t.sites.empty()) { // as far as trees reach in
        constexpr i32 kNear = kStructureReach + 4;
        sites_near(t, seed,
                   {b->origin - IVec3{kNear, 0, kNear},
                    b->origin + IVec3{kBrickSize - 1 + kNear, 0, kBrickSize - 1 + kNear}},
                   &b->sites);
    }
    bool any = land(b.get());
    any = (!b->sites.empty() && draw_sites(t, seed, b->sites, b->origin, b->values)) || any;
    if (any) {
        out->assign(channels, world::kBlocks, b->values);
    }
    return out;
}

} // namespace vf::worldgen
