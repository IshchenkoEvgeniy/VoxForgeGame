// Pieces of the world as files, and the sites of the terrain: world.blueprint.*, world.sites.
// docs/architecture/06-world-systems.md ("Чертежи", "Места"), ADR-093.
#include "app/engine.h"
#include "command/commands.h"
#include "command/params.h"
#include "core/noise.h"
#include "platform/platform.h"
#include "voxel/volume.h"
#include "world/blueprint.h"
#include "worldgen/sites.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <yyjson.h>

namespace vf {
namespace {

using params::check_keys;
using world::Blueprint;

constexpr std::string_view kOwn = "own:"; // saved or opened while the engine runs
constexpr usize kMaxOwn = 1024;
constexpr usize kMaxFile = usize{16} << 20;
constexpr i64 kMaxCells = 16384; // of the grids that world.sites looks through

bool ivec3(yyjson_val* v, IVec3* out) {
    if (!v || !yyjson_is_arr(v) || yyjson_arr_size(v) != 3) {
        return false;
    }
    i32* dst[3] = {&out->x, &out->y, &out->z};
    for (usize i = 0; i < 3; ++i) {
        yyjson_val* c = yyjson_arr_get(v, i);
        if (!yyjson_is_int(c) || std::abs(yyjson_get_sint(c)) > voxel::kCoordLimit) {
            return false;
        }
        *dst[i] = static_cast<i32>(yyjson_get_sint(c));
    }
    return voxel::in_range(*out);
}

bool position(yyjson_val* p, IVec3* out, std::string* error) {
    if (!ivec3(params::get(p, "pos"), out)) {
        *error = "'pos' must be [x, y, z] with integers inside the world";
        return false;
    }
    return true;
}

void write_vec3(JsonWriter& out, IVec3 p) {
    out.begin_array();
    out.i64(p.x);
    out.i64(p.y);
    out.i64(p.z);
    out.end_array();
}

void write_box(JsonWriter& out, const IBox& b) {
    out.begin_array();
    write_vec3(out, b.min);
    write_vec3(out, b.max + IVec3{1, 1, 1});
    out.end_array();
}

void write_marker(JsonWriter& out, std::string_view name, IVec3 pos, world::Side facing) {
    out.begin_object();
    out.key("name");
    out.string(name);
    out.key("pos");
    write_vec3(out, pos);
    out.key("facing");
    out.string(world::kSideNames[static_cast<u32>(facing)]);
    out.end_object();
}

// What it takes to build it, by type.
void write_materials(const VfEngine& e, const Blueprint& b, JsonWriter& out) {
    std::map<std::string_view, u64> count;
    for (const u32 c : b.cells) {
        if (c != Blueprint::kKeep && c != world::kAir) {
            ++count[e.voxels.registry.type_of(static_cast<world::VoxelState>(c)).name];
        }
    }
    out.key("materials");
    out.begin_object();
    for (const auto& [name, n] : count) {
        out.key(name);
        out.u64(n);
    }
    out.end_object();
}

void write_blueprint(const VfEngine& e, const Blueprint& b, JsonWriter& out) {
    out.key("name");
    out.string(b.name);
    out.key("size");
    write_vec3(out, b.size);
    out.key("ground");
    out.i64(b.ground);
    write_materials(e, b, out);
}

const Blueprint* wanted(const VfEngine& e, yyjson_val* p, std::string* error) {
    std::string_view name;
    if (!params::get_str(p, "name", &name, error, true)) {
        return nullptr;
    }
    const Blueprint* b = e.voxels.find_blueprint(name);
    if (!b) {
        *error = std::format("unknown blueprint '{}' (world.blueprint.list)", name);
    }
    return b;
}

// Keeps it under "own:<name>".
bool keep(VfEngine& e, Blueprint b, std::string* error) {
    world::BlueprintSet& own = e.voxels.own_blueprints;
    if (own.size() >= kMaxOwn && !own.contains(b.name)) {
        *error = std::format("more than {} blueprints are open", kMaxOwn);
        return false;
    }
    const std::string name = b.name;
    own[name] = std::make_shared<const Blueprint>(std::move(b));
    return true;
}

VfResult blueprint_save(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view name, path;
    bool air = true;
    u64 ground = 0;
    if (!check_keys(p, {"name", "box", "path", "air", "ground", "markers"}, error) ||
        !params::get_str(p, "name", &name, error, true) || !params::get_str(p, "path", &path, error, false) ||
        !params::get_bool(p, "air", true, &air, error) ||
        !params::get_u64(p, "ground", 0, 0, Blueprint::kMaxSide, &ground, error)) {
        return VF_ERR_INVALID_ARG;
    }
    if (!world::is_voxel_identifier(name)) {
        *error = "'name' expects a-z, 0-9 and _";
        return VF_ERR_INVALID_ARG;
    }
    if (params::get(p, "path") && !path.ends_with(".toml")) {
        *error = "'path' must end with .toml";
        return VF_ERR_INVALID_ARG;
    }
    yyjson_val* corners = params::get(p, "box");
    IBox box;
    if (!corners || !yyjson_is_arr(corners) || yyjson_arr_size(corners) != 2 ||
        !ivec3(yyjson_arr_get(corners, 0), &box.min) || !ivec3(yyjson_arr_get(corners, 1), &box.max)) {
        *error = "'box' must be [[min x, y, z], [max x, y, z]] with integers, max exclusive";
        return VF_ERR_INVALID_ARG;
    }
    box.max = box.max - IVec3{1, 1, 1};
    Blueprint b;
    b.name = std::string(kOwn) + std::string(name);
    b.size = box.size();
    b.ground = static_cast<i32>(ground);
    if (box.empty() || std::max({b.size.x, b.size.y, b.size.z}) > Blueprint::kMaxSide) {
        *error = std::format("'box' must have 1..{} voxels on every axis", Blueprint::kMaxSide);
        return VF_ERR_INVALID_ARG;
    }
    if (!e.voxels.world.box_loaded(box)) {
        *error = "a part of the box is not loaded";
        return VF_ERR_NOT_LOADED;
    }
    yyjson_val* markers = params::get(p, "markers");
    if (markers && (!yyjson_is_arr(markers) || yyjson_arr_size(markers) > 256)) {
        *error = "'markers' expects up to 256 objects {name, pos, facing}";
        return VF_ERR_INVALID_ARG;
    }
    size_t i, n;
    yyjson_val* v;
    yyjson_arr_foreach(markers, i, n, v) {
        std::string_view marker, facing = "north";
        IVec3 at;
        if (!yyjson_is_obj(v) || !check_keys(v, {"name", "pos", "facing"}, error) ||
            !params::get_str(v, "name", &marker, error, true) ||
            !params::get_str(v, "facing", &facing, error, false) || !position(v, &at, error)) {
            *error = std::format("markers[{}]: {}", i, error->empty() ? "must be an object" : *error);
            return VF_ERR_INVALID_ARG;
        }
        const auto side = std::ranges::find_if(world::kSideNames, [&](const char* s) { return facing == s; });
        // The name goes into a text file between quotes.
        if (side == std::end(world::kSideNames) || !box.contains(at) || marker.empty() ||
            marker.size() > 64 || std::ranges::any_of(marker, [](char c) {
                return c == '"' || c == '\\' || static_cast<u8>(c) < 32;
            })) {
            *error = std::format("markers[{}]: needs a plain name, a side and a place inside the box", i);
            return VF_ERR_INVALID_ARG;
        }
        b.markers.push_back({std::string(marker), at - box.min,
                             static_cast<world::Side>(side - std::begin(world::kSideNames))});
    }
    b.cells.resize(static_cast<usize>(box.volume()));
    e.voxels.world.read_box(box, world::kBlocks, b.cells.data()); // in the same order
    if (!air) {
        std::ranges::replace(b.cells, u32{world::kAir}, Blueprint::kKeep);
    }
    // A replay plays the command, but leaves the files alone.
    if (!path.empty() && !e.replay.on() &&
        !platform::file_write_atomic(path, world::blueprint_text(b, e.voxels.registry), error)) {
        return VF_ERR_UNKNOWN;
    }
    out.begin_object();
    write_blueprint(e, b, out);
    out.end_object();
    return keep(e, std::move(b), error) ? VF_OK : VF_ERR_INVALID_ARG;
}

VfResult blueprint_open(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view path, name;
    if (!check_keys(p, {"path", "name"}, error) || !params::get_str(p, "path", &path, error, true) ||
        !params::get_str(p, "name", &name, error, false)) {
        return VF_ERR_INVALID_ARG;
    }
    const std::string id = name.empty() ? platform::path_filename_stem(path) : std::string(name);
    if (!world::is_voxel_identifier(id)) {
        *error = "the name expects a-z, 0-9 and _: give 'name'";
        return VF_ERR_INVALID_ARG;
    }
    std::string text;
    if (!platform::file_read_all(path, &text, kMaxFile, error)) {
        return VF_ERR_UNKNOWN;
    }
    Blueprint b;
    std::vector<std::string> errors;
    if (!world::parse_blueprint(text, path, std::string(kOwn) + id, e.voxels.registry, &b, &errors)) {
        *error = errors.empty() ? "cannot be read" : errors.front();
        return VF_ERR_INVALID_ARG;
    }
    out.begin_object();
    write_blueprint(e, b, out);
    out.end_object();
    return keep(e, std::move(b), error) ? VF_OK : VF_ERR_INVALID_ARG;
}

VfResult blueprint_place(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    IVec3 pos;
    u64 turns = 0;
    if (!check_keys(p, {"name", "pos", "turns"}, error) || !position(p, &pos, error) ||
        !params::get_u64(p, "turns", 0, 0, 3, &turns, error)) {
        return VF_ERR_INVALID_ARG;
    }
    const Blueprint* b = wanted(e, p, error);
    if (!b) {
        return VF_ERR_NOT_FOUND;
    }
    const u32 q = static_cast<u32>(turns);
    const IVec3 size = b->turned_size(q);
    const IVec3 at = pos - IVec3{0, b->ground, 0};
    const IBox box{at, at + size - IVec3{1, 1, 1}};
    if (!voxel::in_range(box.min) || !voxel::in_range(box.max) || !e.voxels.world.box_loaded(box)) {
        *error = "a part of the place is not loaded (nothing was changed)";
        return VF_ERR_NOT_LOADED;
    }
    world::EditBuffer edits;
    for (i32 y = 0; y < size.y; ++y) {
        for (i32 z = 0; z < size.z; ++z) {
            for (i32 x = 0; x < size.x;) { // in runs along X
                const u32 state = b->at(b->source_pos({x, y, z}, q));
                i32 end = x + 1;
                while (end < size.x && b->at(b->source_pos({end, y, z}, q)) == state) {
                    ++end;
                }
                if (state != Blueprint::kKeep) {
                    edits.fill({{at + IVec3{x, y, z}, at + IVec3{end - 1, y, z}},
                                world::kBlocks,
                                e.voxels.turns.turn(static_cast<world::VoxelState>(state), q)});
                }
                x = end;
            }
        }
    }
    const world::EditBuffer* list[] = {&edits};
    const world::EditStats stats = apply_voxel_edits(e, list);
    out.begin_object();
    out.key("changed");
    out.u64(stats.changed);
    out.key("settled"); // by the neighbour rules
    out.u64(stats.settled);
    out.key("box");
    write_box(out, box);
    out.key("markers");
    out.begin_array();
    for (const Blueprint::Marker& m : b->markers) {
        write_marker(out, m.name, at + b->turned_pos(m.pos, q), world::turned(m.facing, q));
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult blueprint_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    out.begin_object();
    out.key("blueprints");
    out.begin_array();
    for (const world::BlueprintSet* set : {&e.voxels.blueprints, &e.voxels.own_blueprints}) {
        for (const auto& [name, b] : *set) {
            out.begin_object();
            out.key("name");
            out.string(name);
            out.key("size");
            write_vec3(out, b->size);
            out.end_object();
        }
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult blueprint_info(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"name"}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    const Blueprint* b = wanted(e, p, error);
    if (!b) {
        return VF_ERR_NOT_FOUND;
    }
    out.begin_object();
    write_blueprint(e, *b, out);
    out.key("markers");
    out.begin_array();
    for (const Blueprint::Marker& m : b->markers) {
        write_marker(out, m.name, m.pos, m.facing);
    }
    out.end_array();
    out.key("joints");
    out.begin_array();
    for (const Blueprint::Joint& j : b->joints) {
        out.begin_object();
        out.key("kind");
        out.string(j.kind);
        out.key("opening");
        write_box(out, j.opening());
        out.key("facing");
        out.string(world::kSideNames[static_cast<u32>(j.facing)]);
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult world_sites(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    IVec3 pos;
    std::string_view name;
    u64 radius = 0, max = 0;
    if (!check_keys(p, {"pos", "radius", "name", "max"}, error) || !position(p, &pos, error) ||
        !params::get_str(p, "name", &name, error, false) ||
        !params::get_u64(p, "radius", 512, 1, 65536, &radius, error) ||
        !params::get_u64(p, "max", 16, 1, 256, &max, error)) {
        return VF_ERR_INVALID_ARG;
    }
    const worldgen::Terrain* t = e.voxels.streamer.terrain();
    if (!t || t->sites.empty()) {
        *error = "the world has no terrain with sites (world.terrains)";
        return VF_ERR_NOT_FOUND;
    }
    if (!name.empty() &&
        std::ranges::find(t->sites, name, &worldgen::Terrain::Site::name) == t->sites.end()) {
        *error = std::format("terrain '{}' has no site '{}'", t->name, name);
        return VF_ERR_NOT_FOUND;
    }
    const u64 seed = e.voxels.streamer.seed();
    const i32 r = static_cast<i32>(radius);
    i64 cells = 0;
    std::vector<std::pair<i64, worldgen::SitePtr>> found; // by distance
    for (u32 k = 0; k < t->sites.size(); ++k) {
        const worldgen::Terrain::Site& s = t->sites[k];
        if (!name.empty() && s.name != name) {
            continue;
        }
        const auto cell = [&](i32 v) { return noise::floor_div(v, s.grid); };
        const i64 side = i64{cell(pos.x + r)} - cell(pos.x - r) + 1;
        cells += side * side;
        if (cells > kMaxCells) {
            *error = "'radius' is too large for the grids of these sites: make it smaller or give 'name'";
            return VF_ERR_INVALID_ARG;
        }
        for (i32 z = cell(pos.z - r); z <= cell(pos.z + r); ++z) {
            for (i32 x = cell(pos.x - r); x <= cell(pos.x + r); ++x) {
                if (worldgen::SitePtr site = worldgen::site_in_cell(*t, seed, k, x, z)) {
                    const IBox& b = site->pieces.front().box;
                    const i64 dx = std::max({b.min.x - pos.x, pos.x - b.max.x, 0});
                    const i64 dz = std::max({b.min.z - pos.z, pos.z - b.max.z, 0});
                    if (const i64 d = dx * dx + dz * dz; d <= i64{r} * r) {
                        found.emplace_back(d, std::move(site));
                    }
                }
            }
        }
    }
    std::ranges::stable_sort(found, {}, [](const auto& f) { return f.first; });
    out.begin_object();
    out.key("found");
    out.u64(found.size());
    out.key("sites");
    out.begin_array();
    for (usize i = 0; i < std::min<usize>(found.size(), max); ++i) {
        const worldgen::SiteLayout& s = *found[i].second;
        out.begin_object();
        out.key("name");
        out.string(t->sites[s.kind].name);
        out.key("box");
        write_box(out, s.box);
        out.key("pieces");
        out.begin_array();
        for (const worldgen::SitePiece& piece : s.pieces) {
            out.begin_object();
            out.key("blueprint");
            out.string(piece.what->name);
            out.key("box");
            write_box(out, piece.box);
            out.key("turns");
            out.u64(piece.turns);
            out.end_object();
        }
        out.end_array();
        out.key("markers");
        out.begin_array();
        for (const worldgen::SitePiece& piece : s.pieces) {
            for (const Blueprint::Marker& m : piece.what->markers) {
                write_marker(out, m.name, piece.box.min + piece.what->turned_pos(m.pos, piece.turns),
                             world::turned(m.facing, piece.turns));
            }
        }
        out.end_array();
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

constexpr u32 kEdit = VF_CMD_FLAG_AI_EXPOSED | VF_CMD_FLAG_DEV_ONLY | VF_CMD_FLAG_CHEAT;
#define VF_NAME_SCHEMA                                                                                       \
    R"("name":{"type":"string","description":"\"pack:tower\" of <pack>/blueprints/*.toml, or \"own:house\", see world.blueprint.list"})"
#define VF_POS_SCHEMA R"("pos":{"type":"array","items":{"type":"integer"},"minItems":3,"maxItems":3})"

} // namespace

void register_blueprint_commands(VfEngine& e) {
    const NativeCommandDesc list[] = {
        {"world.blueprint.save", CmdKind::Command, kEdit,
         "Copies a box of the world, up to 128 voxels a side, into a blueprint 'own:<name>' and, with "
         "'path', "
         "into a text file (docs/architecture/06, \"Чертежи\"). Blueprints without a file are gone when the "
         "engine stops. air: false leaves out the air, so placing it keeps what stands there. ground: how "
         "many "
         "layers are cellar. markers: named places for the game, in world coordinates.",
         R"({"type":"object","properties":{"name":{"type":"string","description":"a-z, 0-9 and _"},"box":{"type":"array","description":"[[min x,y,z],[max x,y,z]], max exclusive","items":{"type":"array","items":{"type":"integer"}},"minItems":2,"maxItems":2},"path":{"type":"string","description":"file to write, *.toml"},"air":{"type":"boolean","default":true},"ground":{"type":"integer","minimum":0,"maximum":128,"default":0},"markers":{"type":"array","items":{"type":"object","properties":{"name":{"type":"string"},)" VF_POS_SCHEMA
         R"(,"facing":{"type":"string","enum":["north","east","south","west","up","down"],"default":"north"}},"required":["name","pos"],"additionalProperties":false}}},"required":["name","box"],"additionalProperties":false})",
         blueprint_save},
        {"world.blueprint.open", CmdKind::Command, kEdit,
         "Reads a blueprint file as 'own:<name>'; without 'name' it is called like the file.",
         R"({"type":"object","properties":{"path":{"type":"string"},"name":{"type":"string","description":"a-z, 0-9 and _"}},"required":["path"],"additionalProperties":false})",
         blueprint_open},
        {"world.blueprint.place", CmdKind::Command, kEdit,
         "Builds a blueprint in the world. pos: its corner with the lowest x and z, on the height of its "
         "ground "
         "layer; turns: quarters clockwise seen from above, doors and stairs turn too. Then the neighbours "
         "connect. Returns the markers in world coordinates.",
         R"({"type":"object","properties":{)" VF_NAME_SCHEMA "," VF_POS_SCHEMA
         R"(,"turns":{"type":"integer","minimum":0,"maximum":3,"default":0}},"required":["name","pos"],"additionalProperties":false})",
         blueprint_place},
        {"world.blueprint.list", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Blueprints of the content packs and those saved or opened here.",
         R"({"type":"object","properties":{},"additionalProperties":false})", blueprint_list},
        {"world.blueprint.info", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "One blueprint: size, how many blocks of each type it takes, markers and joints.",
         R"({"type":"object","properties":{)" VF_NAME_SCHEMA
         R"(},"required":["name"],"additionalProperties":false})",
         blueprint_info},
        {"world.sites", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Buildings and dungeons that the terrain has around a place, the nearest first: their pieces and "
         "markers. Computed: nothing has to be loaded, and what players changed does not show.",
         R"({"type":"object","properties":{)" VF_POS_SCHEMA
         R"(,"radius":{"type":"integer","minimum":1,"maximum":65536,"default":512},"name":{"type":"string","description":"kind of site in the recipe"},"max":{"type":"integer","minimum":1,"maximum":256,"default":16}},"required":["pos"],"additionalProperties":false})",
         world_sites},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
