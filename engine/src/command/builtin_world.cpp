// Built-in voxel world commands and queries: world.*, view.ascii_slice.
// docs/architecture/04-voxel-world.md, 09-ai-integration.md ("Базовый набор инструментов").
#include "app/engine.h"
#include "command/commands.h"
#include "command/params.h"
#include "model/ops.h" // picture axes: slices of the world and of models read the same way
#include "voxel/volume.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <yyjson.h>

namespace vf {
namespace {

using params::check_keys;
using world::ChannelDesc;
using world::ChannelId;
using world::kBlocks;

constexpr u64 kMaxEdits = 65536;            // set_voxels
constexpr i64 kMaxGetVoxels = i64{1} << 18; // get_voxels
constexpr i32 kMaxSliceSide = 512;
constexpr u32 kMaxNewChunks = 1u << 17; // create_chunks
constexpr f64 kMaxRayDistance = 4096;
constexpr std::string_view kSliceChars = "123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
constexpr const char* kNotLoaded =
    "a part of the region is not loaded: load it with world.create_chunks first (nothing was changed)";

// ---- parameters ----

bool ivec3_from(yyjson_val* v, VfIVec3* out) {
    if (!v || !yyjson_is_arr(v) || yyjson_arr_size(v) != 3) {
        return false;
    }
    i32* dst[3] = {&out->x, &out->y, &out->z};
    for (usize i = 0; i < 3; ++i) {
        yyjson_val* c = yyjson_arr_get(v, i);
        if (!yyjson_is_int(c) || yyjson_get_sint(c) < INT32_MIN || yyjson_get_sint(c) > INT32_MAX) {
            return false;
        }
        *dst[i] = static_cast<i32>(yyjson_get_sint(c));
    }
    return true;
}

bool get_position(yyjson_val* v, const char* what, IVec3* out, std::string* error) {
    VfIVec3 p;
    if (!ivec3_from(v, &p)) {
        *error = std::format("{} must be [x, y, z] with integers", what);
        return false;
    }
    *out = {p.x, p.y, p.z};
    if (!voxel::in_range(*out)) {
        *error = std::format("{}: coordinates must lie in {}..{}", what, -voxel::kCoordLimit,
                             voxel::kCoordLimit - 1);
        return false;
    }
    return true;
}

// `box`: [[min], [max]], max exclusive. *given = false if it is absent and optional.
bool get_box(yyjson_val* p, i64 max_volume, IBox* out, std::string* error, bool* given = nullptr) {
    yyjson_val* v = params::get(p, "box");
    if (given) {
        *given = v != nullptr;
        if (!v) {
            return true;
        }
    }
    VfIBox box;
    if (!v || !yyjson_is_arr(v) || yyjson_arr_size(v) != 2 || !ivec3_from(yyjson_arr_get(v, 0), &box.min) ||
        !ivec3_from(yyjson_arr_get(v, 1), &box.max)) {
        *error = "'box' must be [[min x, y, z], [max x, y, z]] with integers, max exclusive";
        return false;
    }
    if (!voxel_box(box, max_volume, out, error)) {
        return false;
    }
    if (out->empty()) {
        *error = "'box' is empty: max is exclusive and must be greater than min on every axis";
        return false;
    }
    return true;
}

bool get_channel(const VfEngine& e, yyjson_val* p, ChannelId* out, std::string* error) {
    std::string_view name = "core:blocks";
    if (!params::get_str(p, "channel", &name, error, false)) {
        return false;
    }
    if (!e.voxels.channels.find(name, out)) {
        *error = std::format("unknown channel '{}' (see world.stats)", name);
        return false;
    }
    return true;
}

// `state` (a name) for core:blocks, `value` (a number) for every other channel: ids of states are
// not stable, so commands and their journal never contain them.
bool get_value(const VfEngine& e, yyjson_val* p, ChannelId channel, u32* out, std::string* error) {
    if (channel == kBlocks) {
        std::string_view name;
        if (params::get(p, "value")) {
            *error = "'value' is for other channels: give 'state', like \"core:granite\"";
            return false;
        }
        if (!params::get_str(p, "state", &name, error, true)) {
            return false;
        }
        world::VoxelState s = 0;
        if (!e.voxels.registry.find_state(name, &s, error)) {
            *error += e.voxels.registry.types().size() == 1
                          ? " (no content is loaded: start the engine with --content <pack folder>)"
                          : " (see world.voxel_types)";
            return false;
        }
        *out = s;
        return true;
    }
    if (params::get(p, "state")) {
        *error = "'state' is for channel core:blocks: give 'value', a number";
        return false;
    }
    u64 v = 0;
    if (!params::get(p, "value")) {
        *error = "missing required parameter 'value'";
        return false;
    }
    if (!params::get_u64(p, "value", 0, 0, e.voxels.channels[channel].max_value(), &v, error)) {
        return false;
    }
    *out = static_cast<u32>(v);
    return true;
}

// ---- output ----

void write_vec3(JsonWriter& out, IVec3 p) {
    out.begin_array();
    out.i64(p.x);
    out.i64(p.y);
    out.i64(p.z);
    out.end_array();
}

void write_box(JsonWriter& out, const IBox& b) {
    if (b.empty()) {
        out.null();
        return;
    }
    out.begin_array();
    write_vec3(out, b.min);
    write_vec3(out, b.max + IVec3{1, 1, 1});
    out.end_array();
}

void write_value(const VfEngine& e, JsonWriter& out, ChannelId channel, u32 value) {
    if (channel == kBlocks) {
        out.key("state");
        out.string(e.voxels.registry.state_name(value));
    } else {
        out.key("value");
        out.u64(value);
    }
}

IBox chunk_box(IVec3 c) {
    const IVec3 o{c.x * voxel::kBrickSize, c.y * voxel::kBrickSize, c.z * voxel::kBrickSize};
    return {o, o + IVec3{voxel::kBrickMask, voxel::kBrickMask, voxel::kBrickMask}};
}

IBox loaded_bounds(const world::VoxelWorld& w) {
    IBox b = IBox::none();
    for (const world::ChunkHandle h : w.sorted_chunks()) {
        b.extend(chunk_box(w.resolve(h)->coord()));
    }
    return b;
}

// ---- commands ----

// {"box"} -> the chunks it touches.
bool get_chunks(const VfEngine& e, yyjson_val* p, IBox* out, std::string* error) {
    IBox box;
    if (!check_keys(p, {"box"}, error) || !get_box(p, INT64_MAX, &box, error)) {
        return false;
    }
    const world::VoxelWorld& w = e.voxels.world;
    if (!w.in_world(box.min) || !w.in_world(box.max)) {
        *error = std::format("the world spans y {}..{}", w.height().min_y, w.height().max_y + 1);
        return false;
    }
    *out = {w.chunk_of(box.min), w.chunk_of(box.max)};
    const IVec3 s = out->size();
    if (static_cast<f64>(s.x) * s.y * s.z > kMaxNewChunks) {
        *error = std::format("the box covers more than {} chunks: split it", kMaxNewChunks);
        return false;
    }
    return true;
}

VfResult world_create_chunks(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    IBox chunks;
    if (!get_chunks(e, p, &chunks, error)) {
        return VF_ERR_INVALID_ARG;
    }
    world::VoxelWorld& w = e.voxels.world;
    const u32 before = w.chunk_count();
    for (i32 y = chunks.min.y; y <= chunks.max.y; ++y) {
        for (i32 z = chunks.min.z; z <= chunks.max.z; ++z) {
            for (i32 x = chunks.min.x; x <= chunks.max.x; ++x) {
                (void)w.create_chunk({x, y, z});
            }
        }
    }
    out.begin_object();
    out.key("created");
    out.u64(w.chunk_count() - before);
    out.key("chunks");
    out.u64(w.chunk_count());
    out.end_object();
    return VF_OK;
}

VfResult world_create(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view name;
    u64 seed = 0;
    bool fresh = false;
    if (!check_keys(p, {"terrain", "seed", "fresh", "keep"}, error) ||
        !params::get_str(p, "terrain", &name, error, false) ||
        !params::get_bool(p, "fresh", false, &fresh, error) ||
        !params::get_u64(p, "seed", e.world_seed, 0, UINT64_MAX, &seed, error)) {
        return VF_ERR_INVALID_ARG;
    }
    const worldgen::Terrain* terrain = e.voxels.find_terrain(name);
    if (!name.empty() && !terrain) {
        *error = std::format("unknown terrain '{}' (world.terrains lists them)", name);
        return VF_ERR_NOT_FOUND;
    }
    std::vector<std::string_view> keep;
    yyjson_val* names = params::get(p, "keep");
    usize i, n;
    yyjson_val* v;
    yyjson_arr_foreach(names, i, n, v) {
        keep.emplace_back(yyjson_is_str(v) ? yyjson_get_str(v) : "");
        if (!e.resources.find(keep.back())) {
            *error = std::format("'keep': no resource '{}', see resource.list", keep.back());
            return VF_ERR_NOT_FOUND;
        }
    }
    if (names && (!yyjson_is_arr(names) || !fresh)) {
        *error = "'keep' is a list of resources that stay with fresh: true";
        return VF_ERR_INVALID_ARG;
    }
    if (fresh) {
        clear_world(e, seed, keep);
    }
    create_world(e, terrain, seed);
    out.begin_object();
    out.key("terrain");
    terrain ? out.string(terrain->name) : out.null();
    out.key("seed");
    out.string(std::to_string(seed)); // may not fit into a JSON number of the client
    out.end_object();
    return VF_OK;
}

VfResult world_generate(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    IBox chunks;
    if (!get_chunks(e, p, &chunks, error)) {
        return VF_ERR_INVALID_ARG;
    }
    if (!e.voxels.streamer.terrain()) {
        *error =
            "the world has no terrain: world.create {\"terrain\": ...} first (world.terrains lists them), "
            "or load empty chunks with world.create_chunks";
        return VF_ERR_NOT_FOUND;
    }
    const u32 created = e.voxels.streamer.load_box(e.voxels.world, e.jobs, chunks);
    out.begin_object();
    out.key("created");
    out.u64(created);
    out.key("chunks");
    out.u64(e.voxels.world.chunk_count());
    out.end_object();
    return VF_OK;
}

VfResult world_interest_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view name;
    u64 radius = 0, height = 0;
    worldgen::Interest s;
    yyjson_val* who = params::get(p, "entity");
    if (!check_keys(p, {"name", "pos", "entity", "radius", "height"}, error) ||
        !params::get_str(p, "name", &name, error, true) ||
        (!who && !get_position(params::get(p, "pos"), "'pos'", &s.pos, error)) ||
        !params::get_u64(p, "radius", 8, 0, worldgen::kMaxRadius, &radius, error) ||
        !params::get_u64(p, "height", 4, 0, worldgen::kMaxRadius, &height, error)) {
        return VF_ERR_INVALID_ARG;
    }
    if (name.empty() || name.size() > 64) {
        *error = "'name' must have 1..64 characters";
        return VF_ERR_INVALID_ARG;
    }
    const VfEntity entity = who && yyjson_is_uint(who) ? yyjson_get_uint(who) : 0;
    if (who) {
        const auto* at = entity != 0 && !params::get(p, "pos") && e.world.alive(entity)
                             ? static_cast<const VfTransform*>(
                                   e.world.get(entity, *e.world.component(e.entities.transform)))
                             : nullptr;
        if (!at) {
            *error = "'entity' must be a living entity with core:transform, and 'pos' left out";
            return VF_ERR_INVALID_ARG;
        }
        constexpr f64 kLimit = 1e6;
        s.pos = {static_cast<i32>(std::floor(std::clamp(at->pos.x, -kLimit, kLimit))),
                 static_cast<i32>(std::floor(std::clamp(at->pos.y, -kLimit, kLimit))),
                 static_cast<i32>(std::floor(std::clamp(at->pos.z, -kLimit, kLimit)))};
    }
    s.name = name;
    s.radius = static_cast<i32>(radius);
    s.height = static_cast<i32>(height);
    if (!e.voxels.streamer.set_source(s, error)) {
        return VF_ERR_INVALID_ARG;
    }
    std::erase_if(e.voxels.followers, [&](const VoxelRuntime::Follower& f) { return f.source == s.name; });
    if (who) {
        e.voxels.followers.push_back({s.name, entity});
    }
    out.begin_object();
    out.key("sources");
    out.u64(e.voxels.streamer.sources().size());
    out.end_object();
    return VF_OK;
}

VfResult world_interest_remove(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view name;
    if (!check_keys(p, {"name"}, error) || !params::get_str(p, "name", &name, error, true)) {
        return VF_ERR_INVALID_ARG;
    }
    if (!e.voxels.streamer.remove_source(name)) {
        *error = std::format("no source of interest '{}' (world.stream_status lists them)", name);
        return VF_ERR_NOT_FOUND;
    }
    out.begin_object();
    out.key("sources");
    out.u64(e.voxels.streamer.sources().size());
    out.end_object();
    return VF_OK;
}

VfResult apply_command_edits(VfEngine& e, const world::EditBuffer& edits, JsonWriter& out) {
    const world::EditBuffer* list[] = {&edits};
    const world::EditStats stats = apply_voxel_edits(e, list);
    out.begin_object();
    out.key("changed");
    out.u64(stats.changed);
    if (e.voxels.blocks.has_rules()) {
        out.key("settled"); // by the neighbour rules
        out.u64(stats.settled);
    }
    out.end_object();
    return VF_OK;
}

VfResult world_fill_box(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    world::BoxEdit edit{};
    if (!check_keys(p, {"box", "state", "channel", "value"}, error) ||
        !get_box(p, kMaxVoxelFill, &edit.box, error) || !get_channel(e, p, &edit.channel, error) ||
        !get_value(e, p, edit.channel, &edit.value, error)) {
        return VF_ERR_INVALID_ARG;
    }
    if (!e.voxels.world.box_loaded(edit.box)) {
        *error = kNotLoaded;
        return VF_ERR_NOT_LOADED;
    }
    world::EditBuffer edits;
    edits.fill(edit);
    return apply_command_edits(e, edits, out);
}

VfResult world_set_voxels(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    ChannelId channel = kBlocks;
    if (!check_keys(p, {"voxels", "channel"}, error) || !get_channel(e, p, &channel, error)) {
        return VF_ERR_INVALID_ARG;
    }
    yyjson_val* arr = params::get(p, "voxels");
    if (!arr || !yyjson_is_arr(arr) || yyjson_arr_size(arr) == 0 || yyjson_arr_size(arr) > kMaxEdits) {
        *error = std::format("'voxels' must be an array of 1..{} objects {{pos, state | value}}", kMaxEdits);
        return VF_ERR_INVALID_ARG;
    }
    std::vector<world::VoxelEdit> edits;
    edits.reserve(yyjson_arr_size(arr));
    size_t idx, max;
    yyjson_val* v;
    yyjson_arr_foreach(arr, idx, max, v) {
        world::VoxelEdit edit{};
        edit.channel = channel;
        std::string why;
        if (!yyjson_is_obj(v)) {
            why = "must be an object {pos, state | value}";
        } else if (check_keys(v, {"pos", "state", "value"}, &why) &&
                   get_position(params::get(v, "pos"), "'pos'", &edit.pos, &why)) {
            (void)get_value(e, v, channel, &edit.value, &why);
        }
        if (!why.empty()) {
            *error = std::format("voxels[{}]: {}", idx, why);
            return VF_ERR_INVALID_ARG;
        }
        if (!e.voxels.world.find_chunk(world::VoxelWorld::chunk_of(edit.pos)).valid()) {
            *error = std::format("voxels[{}]: {}", idx, kNotLoaded);
            return VF_ERR_NOT_LOADED;
        }
        edits.push_back(edit);
    }
    world::EditBuffer buffer;
    buffer.add(edits.data(), static_cast<u32>(edits.size()));
    return apply_command_edits(e, buffer, out);
}

// Places one block the way a person would: turned by its `orient` rules, both halves of a door.
VfResult world_place(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    IVec3 pos;
    u32 state = 0;
    std::string_view name, look = "north", face = "up";
    if (!check_keys(p, {"pos", "state", "look", "face", "hit_y"}, error) ||
        !get_position(params::get(p, "pos"), "'pos'", &pos, error) ||
        !get_value(e, p, kBlocks, &state, error) || !params::get_str(p, "state", &name, error, true) ||
        !params::get_str(p, "look", &look, error, false) ||
        !params::get_str(p, "face", &face, error, false)) {
        return VF_ERR_INVALID_ARG;
    }
    blocks::Placement how;
    const auto dir = [&](std::string_view text, u8 count, u8* d) {
        for (u8 i = 0; i < count; ++i) {
            if (text == blocks::kDirName[i]) {
                *d = i;
                return true;
            }
        }
        return false;
    };
    if (!dir(look, 4, &how.look) || !dir(face, 6, &how.face)) {
        *error = "'look' must be north, east, south or west; 'face' also up or down";
        return VF_ERR_INVALID_ARG;
    }
    if (yyjson_val* v = params::get(p, "hit_y")) {
        if (!yyjson_is_num(v) || !(yyjson_get_num(v) >= 0 && yyjson_get_num(v) <= 1)) {
            *error = "'hit_y' must be 0..1, the height of the click in the block";
            return VF_ERR_INVALID_ARG;
        }
        how.hit_y = static_cast<f32>(yyjson_get_num(v));
    }
    std::vector<world::VoxelEdit> edits;
    const blocks::Cell cell = e.voxels.blocks.cell(state);
    if (!cell.type) {
        edits.push_back({pos, kBlocks, state}); // air
    } else {
        std::vector<std::string> fixed; // properties written in `state`
        const usize open = name.find('[');
        for (const blocks::Property& prop : cell.type->props()) {
            for (usize at = open; at != std::string_view::npos; at = name.find(',', at + 1)) {
                usize from = name.find_first_not_of(" ", at + 1);
                if (from != std::string_view::npos && name.substr(from).starts_with(prop.name) &&
                    name.find_first_of(" =", from) == from + prop.name.size()) {
                    fixed.push_back(prop.name);
                }
            }
        }
        const u32 first = state - cell.state;
        u32 local = cell.state;
        blocks::orient(*cell.type, how, fixed, &local);
        const i32 tall = cell.type->tall;
        if (tall >= 0) { // the lower half here, the upper one above
            local = blocks::with_value(cell.type->props(), local, static_cast<u32>(tall), 0);
            edits.push_back(
                {pos + IVec3{0, 1, 0}, kBlocks,
                 first + blocks::with_value(cell.type->props(), local, static_cast<u32>(tall), 1)});
        }
        edits.push_back({pos, kBlocks, first + local});
    }
    for (const world::VoxelEdit& x : edits) {
        if (!voxel::in_range(x.pos) ||
            !e.voxels.world.find_chunk(world::VoxelWorld::chunk_of(x.pos)).valid()) {
            *error = kNotLoaded;
            return VF_ERR_NOT_LOADED;
        }
    }
    world::EditBuffer buffer;
    buffer.add(edits.data(), static_cast<u32>(edits.size()));
    const world::EditBuffer* list[] = {&buffer};
    const world::EditStats stats = apply_voxel_edits(e, list);
    u32 now = 0;
    (void)e.voxels.world.get(pos, kBlocks, &now);
    out.begin_object();
    out.key("state");
    out.string(e.voxels.registry.state_name(now));
    out.key("changed");
    out.u64(stats.changed);
    out.key("settled");
    out.u64(stats.settled);
    out.end_object();
    return VF_OK;
}

// Switches a block the way a hand would: `interact` of its type.
VfResult world_use(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    IVec3 pos;
    if (!check_keys(p, {"pos"}, error) || !get_position(params::get(p, "pos"), "'pos'", &pos, error)) {
        return VF_ERR_INVALID_ARG;
    }
    u32 state = 0;
    if (!e.voxels.world.get(pos, kBlocks, &state)) {
        *error = kNotLoaded;
        return VF_ERR_NOT_LOADED;
    }
    blocks::Cell cell = e.voxels.blocks.cell(state);
    if (!cell.type || cell.type->interact < 0) {
        *error = std::format("'{}' has nothing to switch: its type has no 'interact'",
                             e.voxels.registry.state_name(state));
        return VF_ERR_INVALID_ARG;
    }
    const std::span<const blocks::Property> props = cell.type->props();
    const u32 prop = static_cast<u32>(cell.type->interact);
    const u32 value = 1 - blocks::state_value(props, cell.state, prop);
    world::EditBuffer edits;
    const auto put = [&](IVec3 at, u32 whole, u32 local) {
        const world::VoxelEdit edit{at, kBlocks,
                                    whole - local + blocks::with_value(props, local, prop, value)};
        edits.add(&edit, 1);
    };
    put(pos, state, cell.state);
    if (cell.type->tall >= 0) { // the other half
        const bool upper = blocks::state_value(props, cell.state, static_cast<u32>(cell.type->tall)) == 1;
        const IVec3 at = pos + IVec3{0, upper ? -1 : 1, 0};
        u32 other = 0;
        if (e.voxels.world.get(at, kBlocks, &other) && e.voxels.blocks.cell(other).type == cell.type) {
            put(at, other, e.voxels.blocks.cell(other).state);
        }
    }
    const world::EditBuffer* list[] = {&edits};
    const world::EditStats stats = apply_voxel_edits(e, list);
    (void)e.voxels.world.get(pos, kBlocks, &state);
    out.begin_object();
    out.key("state");
    out.string(e.voxels.registry.state_name(state));
    out.key("changed");
    out.u64(stats.changed);
    out.end_object();
    return VF_OK;
}

VfResult world_save(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view path;
    bool overwrite = false, background = false;
    if (!check_keys(p, {"path", "overwrite", "background"}, error) ||
        !params::get_str(p, "path", &path, error, false) ||
        !params::get_bool(p, "overwrite", false, &overwrite, error) ||
        !params::get_bool(p, "background", false, &background, error)) {
        return VF_ERR_INVALID_ARG;
    }
    if (const VfResult r = start_world_save(e, path, overwrite, background, error); r != VF_OK) {
        return r;
    }
    const WorldSaveState& s = e.voxels.save;
    out.begin_object();
    out.key("path");
    out.string(background ? s.job->request.dir : s.dir);
    out.key("running");
    out.boolean(background);
    out.key("chunks"); // written: only those that changed since the last save
    out.u64(background ? s.job->snapshot.chunks.size() : s.last.chunks);
    if (!background) {
        out.key("regions");
        out.u64(s.last.regions);
        out.key("bytes");
        out.u64(s.last.bytes);
    }
    const StateCounts& counts = background ? s.job->counts : s.last_counts;
    out.key("entities");
    out.u64(counts.entities);
    out.key("left_out"); // without core:persistent
    out.u64(counts.left_out);
    out.key("resources");
    out.u64(counts.resources);
    out.end_object();
    return VF_OK;
}

VfResult world_load(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view path;
    bool allow_missing = false;
    if (!check_keys(p, {"path", "allow_missing"}, error) || !params::get_str(p, "path", &path, error, true) ||
        !params::get_bool(p, "allow_missing", false, &allow_missing, error)) {
        return VF_ERR_INVALID_ARG;
    }
    LoadReport report;
    if (const VfResult r = load_world(e, path, allow_missing, &report, error); r != VF_OK) {
        return r;
    }
    const world::SaveManifest& m = report.manifest;
    out.begin_object();
    out.key("name");
    out.string(m.name);
    out.key("chunks");
    out.u64(e.voxels.world.chunk_count());
    out.key("entities"); // null: an old save without them, those of the engine stay
    report.has_state ? out.u64(report.counts.entities) : out.null();
    out.key("asleep");
    out.u64(report.counts.asleep);
    out.key("resources");
    out.u64(report.counts.resources);
    out.key("saved_tick");
    out.u64(m.tick);
    out.key("saved_seed");
    out.string(std::to_string(m.seed));
    out.key("missing");
    out.begin_array();
    for (const std::string& name : report.missing) {
        out.string(name);
    }
    out.end_array();
    out.key("lost");
    out.begin_array();
    for (const std::string& name : report.lost) {
        out.string(name);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

void write_autosave(const VfEngine& e, JsonWriter& out) {
    const WorldSaveState& s = e.voxels.save;
    out.begin_object();
    out.key("seconds");
    out.u64(s.autosave_seconds);
    out.key("on_exit");
    out.boolean(s.autosave_on_exit);
    out.key("next_in"); // seconds of the world; null: off, or the world has no folder yet
    if (s.autosave_ticks == 0 || s.dir.empty()) {
        out.null();
    } else {
        const u64 left = s.autosave_due > e.ticks_run ? s.autosave_due - e.ticks_run : 0;
        out.f64(static_cast<f64>(left) / static_cast<f64>(e.args.tick_rate));
    }
    out.end_object();
}

VfResult world_autosave(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    const WorldSaveState& s = e.voxels.save;
    u64 seconds = 0;
    bool on_exit = false;
    if (!check_keys(p, {"seconds", "on_exit"}, error) ||
        !params::get_u64(p, "seconds", s.autosave_seconds, 0, 86'400, &seconds, error) ||
        !params::get_bool(p, "on_exit", s.autosave_on_exit, &on_exit, error)) {
        return VF_ERR_INVALID_ARG;
    }
    if (seconds != 0 && seconds < 5) {
        *error = "'seconds' must be 0 (off) or 5..86400";
        return VF_ERR_INVALID_ARG;
    }
    if (params::get(p, "seconds") || params::get(p, "on_exit")) {
        set_autosave(e, static_cast<u32>(seconds), on_exit);
    }
    write_autosave(e, out);
    return VF_OK;
}

VfResult world_grow(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    IBox box;
    if (!check_keys(p, {"box", "seconds"}, error) || !get_box(p, kMaxVoxelRead, &box, error)) {
        return VF_ERR_INVALID_ARG;
    }
    const f64 seconds = yyjson_get_num(params::get(p, "seconds")); // 0: missing or no number
    if (!(seconds > 0 && seconds <= 86'400)) {
        *error = "'seconds' must be more than 0, up to 86400";
        return VF_ERR_INVALID_ARG;
    }
    const HurryResult r = hurry_life(e, box, seconds);
    out.begin_object();
    out.key("changed");
    out.u64(r.changed);
    out.key("structures");
    out.u64(r.grown);
    out.end_object();
    return VF_OK;
}

// ---- queries ----

VfResult world_growth(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    const LifeRuntime& l = e.voxels.living;
    out.begin_object();
    out.key("chunks");
    out.u64(l.life.chunks());
    out.key("beats");
    out.u64(l.life.beats());
    out.key("changed");
    out.u64(l.life.changed());
    out.key("structures");
    out.u64(l.grown_total);
    out.key("no_room");
    out.u64(l.no_room);
    out.end_object();
    return VF_OK;
}

VfResult world_save_status(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    poll_world_save(e, false);
    const WorldSaveState& s = e.voxels.save;
    u64 unsaved = 0;
    for (const world::Chunk* c : e.voxels.world.all_chunks()) {
        unsaved += c->unsaved();
    }
    out.begin_object();
    out.key("path");
    s.dir.empty() ? out.null() : out.string(s.dir);
    out.key("running");
    out.boolean(s.job != nullptr);
    out.key("unsaved_chunks");
    out.u64(unsaved);
    out.key("autosave");
    write_autosave(e, out);
    out.key("last");
    if (!s.has_last) {
        out.null();
    } else {
        out.begin_object();
        out.key("ok");
        out.boolean(s.last_error.empty());
        if (!s.last_error.empty()) {
            out.key("error");
            out.string(s.last_error);
        } else {
            out.key("chunks");
            out.u64(s.last.chunks);
            out.key("regions");
            out.u64(s.last.regions);
            out.key("bytes");
            out.u64(s.last.bytes);
        }
        out.key("ms");
        out.f64(s.last_ms);
        out.end_object();
    }
    out.end_object();
    return VF_OK;
}

VfResult world_terrains(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    const auto state = [&](world::VoxelState s) { out.string(e.voxels.registry.state_name(s)); };
    out.begin_array();
    for (const worldgen::Terrain& t : e.voxels.terrains) {
        out.begin_object();
        out.key("name");
        out.string(t.name);
        out.key("rock");
        state(t.rock);
        out.key("height_range"); // of the ground
        out.begin_array();
        out.i64(t.base - t.amplitude);
        out.i64(t.base + t.amplitude);
        out.end_array();
        out.key("fluid");
        state(t.fluid);
        out.key("fluid_level");
        out.i64(t.fluid_level);
        out.key("caves");
        out.boolean(t.cave_scale > 0);
        out.key("veins");
        out.begin_array();
        for (const worldgen::Terrain::Vein& v : t.veins) {
            state(v.state);
        }
        out.end_array();
        out.key("biomes");
        out.begin_array();
        for (const worldgen::Terrain::Biome& b : t.biomes) {
            out.string(b.name);
        }
        out.end_array();
        out.key("sites"); // world.sites tells where they are
        out.begin_array();
        for (const worldgen::Terrain::Site& s : t.sites) {
            out.string(s.name);
        }
        out.end_array();
        out.end_object();
    }
    out.end_array();
    return VF_OK;
}

// The biome of a column, or the nearest column of a biome. Computed: nothing has to be loaded.
VfResult world_biome(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    IVec3 pos;
    std::string_view find;
    if (!check_keys(p, {"pos", "find"}, error) ||
        !get_position(params::get(p, "pos"), "'pos'", &pos, error) ||
        !params::get_str(p, "find", &find, error, false)) {
        return VF_ERR_INVALID_ARG;
    }
    const worldgen::Terrain* t = e.voxels.streamer.terrain();
    if (!t || t->biomes.empty()) {
        *error = "the world has no terrain with biomes (world.terrains)";
        return VF_ERR_NOT_FOUND;
    }
    const u64 seed = e.voxels.streamer.seed();
    i32 id = worldgen::biome_at(*t, seed, pos.x, pos.z);
    if (!find.empty()) {
        const auto it = std::find_if(t->biomes.begin(), t->biomes.end(),
                                     [&](const worldgen::Terrain::Biome& b) { return b.name == find; });
        if (it == t->biomes.end()) {
            *error = std::format("terrain '{}' has no biome '{}' (world.terrains)", t->name, find);
            return VF_ERR_NOT_FOUND;
        }
        const i32 wanted = static_cast<i32>(it - t->biomes.begin());
        constexpr i32 kStep = 32, kRings = 128; // 66 000 columns at most
        IVec3 found = pos;
        for (i32 r = 0; r <= kRings && id != wanted; ++r) {
            for (i32 i = 0; i < std::max(1, 8 * r) && id != wanted; ++i) {
                const i32 side = r == 0 ? 0 : i / (2 * r), k = r == 0 ? 0 : i % (2 * r) - r;
                const i32 dx = side == 0 ? k : side == 1 ? r : side == 2 ? -k : -r;
                const i32 dz = side == 0 ? -r : side == 1 ? k : side == 2 ? r : -k;
                found = {pos.x + dx * kStep, 0, pos.z + dz * kStep};
                id = worldgen::biome_at(*t, seed, found.x, found.z);
            }
        }
        if (id != wanted) {
            *error = std::format("no '{}' within {} voxels", find, kStep * kRings);
            return VF_ERR_NOT_FOUND;
        }
        pos = found;
    }
    pos.y = worldgen::terrain_height(*t, seed, pos.x, pos.z);
    out.begin_object();
    out.key("biome");
    id < 0 ? out.null() : out.string(t->biomes[static_cast<usize>(id)].name);
    out.key("pos"); // the first open voxel above the ground
    write_vec3(out, pos);
    out.end_object();
    return VF_OK;
}

VfResult world_stream_status(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    const worldgen::Streamer& s = e.voxels.streamer;
    const world::VoxelWorld& w = e.voxels.world;
    out.begin_object();
    out.key("terrain");
    s.terrain() ? out.string(s.terrain()->name) : out.null();
    out.key("seed");
    out.string(std::to_string(s.seed()));
    out.key("sources");
    out.begin_array();
    for (const worldgen::Interest& i : s.sources()) {
        out.begin_object();
        out.key("name");
        out.string(i.name);
        out.key("pos");
        write_vec3(out, i.pos);
        out.key("radius");
        out.i64(i.radius);
        out.key("height");
        out.i64(i.height);
        out.end_object();
    }
    out.end_array();
    out.key("idle"); // every wanted chunk is loaded
    out.boolean(s.idle());
    out.key("in_flight");
    out.u64(s.in_flight());
    out.key("chunks");
    out.u64(w.chunk_count());
    out.key("parked_chunks");
    out.u64(w.parked_count());
    out.key("parked_bytes");
    out.u64(w.parked_bytes());
    out.key("total");
    out.begin_object();
    const std::pair<const char*, u64> totals[] = {{"generated", s.stats().generated},
                                                  {"unloaded", s.stats().unloaded},
                                                  {"parked", s.stats().parked},
                                                  {"restored", s.stats().restored},
                                                  {"cancelled", s.stats().cancelled}};
    for (const auto& [key, value] : totals) {
        out.key(key);
        out.u64(value);
    }
    out.end_object();
    out.end_object();
    return VF_OK;
}

VfResult world_get_voxels(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    IBox box;
    ChannelId channel = kBlocks;
    u64 limit = 0;
    if (!check_keys(p, {"box", "channel", "limit"}, error) || !get_box(p, kMaxGetVoxels, &box, error) ||
        !get_channel(e, p, &channel, error) ||
        !params::get_u64(p, "limit", 1000, 1, kMaxEdits, &limit, error)) {
        return VF_ERR_INVALID_ARG;
    }
    std::vector<u32> values(static_cast<usize>(box.volume()));
    const bool loaded = e.voxels.world.read_box(box, channel, values.data());
    const u32 def = e.voxels.channels[channel].default_value;
    u64 total = 0;
    out.begin_object();
    out.key("voxels");
    out.begin_array();
    usize i = 0;
    for (i32 y = box.min.y; y <= box.max.y; ++y) {
        for (i32 z = box.min.z; z <= box.max.z; ++z) {
            for (i32 x = box.min.x; x <= box.max.x; ++x, ++i) {
                if (values[i] != def && ++total <= limit) {
                    out.begin_object();
                    out.key("pos");
                    write_vec3(out, {x, y, z});
                    write_value(e, out, channel, values[i]);
                    out.end_object();
                }
            }
        }
    }
    out.end_array();
    out.key("total");
    out.u64(total);
    out.key("truncated");
    out.boolean(total > limit);
    out.key("loaded");
    out.boolean(loaded);
    out.end_object();
    return VF_OK;
}

VfResult world_find_voxels(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    IBox box = {{-voxel::kCoordLimit, -voxel::kCoordLimit, -voxel::kCoordLimit},
                {voxel::kCoordLimit - 1, voxel::kCoordLimit - 1, voxel::kCoordLimit - 1}};
    bool given = false;
    u64 limit = 0;
    std::string_view type, state;
    if (!check_keys(p, {"type", "state", "box", "limit"}, error) ||
        !get_box(p, INT64_MAX, &box, error, &given) ||
        !params::get_u64(p, "limit", 100, 0, kMaxEdits, &limit, error) ||
        !params::get_str(p, "type", &type, error, false) ||
        !params::get_str(p, "state", &state, error, false)) {
        return VF_ERR_INVALID_ARG;
    }
    if (type.empty() == state.empty()) {
        *error = "give either 'type' (any state of it, like \"core:log\") or 'state' (\"core:log[axis=y]\")";
        return VF_ERR_INVALID_ARG;
    }
    u32 first = 0, last = 0; // states [first, last)
    if (!type.empty()) {
        const world::VoxelType* t = e.voxels.registry.find_type(type);
        if (!t) {
            *error = std::format("unknown voxel type '{}' (see world.voxel_types)", type);
            return VF_ERR_NOT_FOUND;
        }
        first = t->first_state;
        last = first + t->state_count;
    } else {
        world::VoxelState s = 0;
        if (!e.voxels.registry.find_state(state, &s, error)) {
            return VF_ERR_NOT_FOUND;
        }
        first = s;
        last = first + 1;
    }
    const world::VoxelWorld& w = e.voxels.world;
    const auto wanted = [&](u32 v) { return v >= first && v < last; };
    u64 count = 0;
    IBox bounds = IBox::none();
    std::vector<IVec3> found;
    w.for_loaded(box, [&](world::ChunkHandle, const world::Chunk& c, const IBox& part) {
        const world::ChannelData* d = c.channel(kBlocks);
        const voxel::Brick* b = d ? d->brick() : nullptr;
        u16 uniform = 0;
        if (!b || b->uniform_value(&uniform)) { // whole chunk: no scan needed
            if (!wanted(uniform)) {
                return;
            }
            if (found.size() >= limit) {
                count += static_cast<u64>(part.volume());
                bounds.extend(part);
                return;
            }
        } else if (b->mode() == voxel::Brick::Mode::Paletted &&
                   std::none_of(b->palette().begin(), b->palette().end(), wanted)) {
            return;
        }
        for (i32 y = part.min.y; y <= part.max.y; ++y) {
            for (i32 z = part.min.z; z <= part.max.z; ++z) {
                for (i32 x = part.min.x; x <= part.max.x; ++x) {
                    const u32 idx = voxel::local_index(static_cast<u32>(x & 31), static_cast<u32>(y & 31),
                                                       static_cast<u32>(z & 31));
                    if (wanted(c.get(w.channels(), kBlocks, idx))) {
                        ++count;
                        bounds.extend(IVec3{x, y, z});
                        if (found.size() < limit) {
                            found.push_back({x, y, z});
                        }
                    }
                }
            }
        }
    });
    out.begin_object();
    out.key("count");
    out.u64(count);
    out.key("bounds");
    write_box(out, bounds);
    out.key("positions");
    out.begin_array();
    for (const IVec3 v : found) {
        write_vec3(out, v);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult world_raycast(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"origin", "dir", "max_distance"}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    f64 v[2][3] = {};
    const char* keys[2] = {"origin", "dir"};
    for (int k = 0; k < 2; ++k) {
        yyjson_val* a = params::get(p, keys[k]);
        bool ok = a && yyjson_is_arr(a) && yyjson_arr_size(a) == 3;
        for (usize i = 0; ok && i < 3; ++i) {
            yyjson_val* c = yyjson_arr_get(a, i);
            ok = yyjson_is_num(c) && std::fabs(yyjson_get_num(c)) < voxel::kCoordLimit;
            v[k][i] = ok ? yyjson_get_num(c) : 0;
        }
        if (!ok) {
            *error = std::format("'{}' must be [x, y, z] with numbers", keys[k]);
            return VF_ERR_INVALID_ARG;
        }
    }
    if (v[1][0] == 0 && v[1][1] == 0 && v[1][2] == 0) {
        *error = "'dir' must not be zero";
        return VF_ERR_INVALID_ARG;
    }
    f64 distance = 256;
    if (yyjson_val* d = params::get(p, "max_distance")) {
        if (!yyjson_is_num(d) || !(yyjson_get_num(d) > 0) || yyjson_get_num(d) > kMaxRayDistance) {
            *error = std::format("'max_distance' must be a number above 0, up to {}", kMaxRayDistance);
            return VF_ERR_INVALID_ARG;
        }
        distance = yyjson_get_num(d);
    }
    world::VoxelRayHit hit;
    const bool ok = world::raycast(e.voxels.world, e.voxels.registry, v[0], v[1], distance, &hit);
    constexpr const char* kFaces[] = {"+x", "-x", "+y", "-y", "+z", "-z", "inside"};
    out.begin_object();
    out.key("hit");
    out.boolean(ok);
    if (ok) {
        out.key("pos");
        write_vec3(out, hit.voxel);
        out.key("face");
        out.string(kFaces[hit.face]);
        out.key("distance");
        out.f64(hit.distance);
        write_value(e, out, kBlocks, hit.state);
    }
    out.end_object();
    return VF_OK;
}

const char* storage_name(world::ChannelStorage s) {
    switch (s) {
    case world::ChannelStorage::Dense:
        return "dense";
    case world::ChannelStorage::Sparse:
        return "sparse";
    case world::ChannelStorage::Bitset:
        return "bitset";
    case world::ChannelStorage::Paletted:
        break;
    }
    return "paletted";
}

VfResult world_stats(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    const VoxelRuntime& s = e.voxels;
    const world::VoxelWorld& w = s.world;
    u64 non_air = 0, block_bytes = 0;
    std::vector<u64> used(s.channels.count());
    for (const world::ChunkHandle h : w.sorted_chunks()) {
        const world::Chunk* c = w.resolve(h);
        for (ChannelId ch = 0; ch < s.channels.count(); ++ch) {
            used[ch] += c->channel(ch) != nullptr;
        }
        if (const world::ChannelData* d = c->channel(kBlocks)) {
            non_air += d->brick()->count_nonzero();
            block_bytes += d->memory_bytes();
        }
    }
    out.begin_object();
    out.key("chunks");
    out.u64(w.chunk_count());
    out.key("chunks_with_blocks");
    out.u64(used[kBlocks]);
    out.key("bounds"); // of the loaded chunks
    write_box(out, loaded_bounds(w));
    out.key("height");
    out.begin_array();
    out.i64(w.height().min_y);
    out.i64(w.height().max_y + 1);
    out.end_array();
    out.key("non_air");
    out.u64(non_air);
    out.key("memory_bytes");
    out.u64(w.memory_bytes());
    out.key("block_bytes");
    out.u64(block_bytes);
    out.key("voxel_types");
    out.u64(s.registry.types().size());
    out.key("voxel_states");
    out.u64(s.registry.state_count());
    out.key("edits");
    out.begin_object();
    out.key("changed_total");
    out.u64(s.changed_total);
    out.key("not_loaded_total");
    out.u64(s.not_loaded_total);
    out.end_object();
    out.key("channels");
    out.begin_array();
    for (ChannelId ch = 0; ch < s.channels.count(); ++ch) {
        const ChannelDesc& d = s.channels[ch];
        out.begin_object();
        out.key("name");
        out.string(d.name);
        out.key("doc");
        out.string(d.doc);
        out.key("bits");
        out.u64(d.bits);
        out.key("storage");
        out.string(storage_name(d.storage));
        out.key("derived");
        out.boolean(d.derived);
        out.key("default");
        out.u64(d.default_value);
        out.key("chunks");
        out.u64(used[ch]);
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult world_voxel_types(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view prefix;
    if (!check_keys(p, {"prefix"}, error) || !params::get_str(p, "prefix", &prefix, error, false)) {
        return VF_ERR_INVALID_ARG;
    }
    constexpr std::pair<u8, const char*> kFlags[] = {{world::kVoxelSolid, "solid"},
                                                     {world::kVoxelOpaque, "opaque"},
                                                     {world::kVoxelFullCube, "full_cube"},
                                                     {world::kVoxelFluid, "fluid"},
                                                     {world::kVoxelClimbable, "climbable"}};
    out.begin_array();
    for (const world::VoxelType& t : e.voxels.registry.types()) {
        if (!t.name.starts_with(prefix)) {
            continue;
        }
        out.begin_object();
        out.key("name");
        out.string(t.name);
        out.key("default_state");
        out.string(e.voxels.registry.state_name(t.default_state));
        out.key("states");
        out.u64(t.state_count);
        out.key("properties");
        out.begin_object();
        for (const world::VoxelProperty& prop : t.properties) {
            out.key(prop.name);
            out.begin_array();
            for (const std::string& value : prop.values) {
                out.string(value);
            }
            out.end_array();
        }
        out.end_object();
        out.key("flags");
        out.begin_array();
        for (const auto& [bit, name] : kFlags) {
            if (t.flags & bit) {
                out.string(name);
            }
        }
        out.end_array();
        out.key("hardness");
        out.f64(t.hardness);
        out.key("light");
        out.begin_array();
        for (const u8 l : t.light) {
            out.u64(l);
        }
        out.end_array();
        out.key("ascii");
        out.string(std::string_view(&t.ascii, 1));
        out.end_object();
    }
    out.end_array();
    return VF_OK;
}

i32& axis_of(IVec3& p, i32 axis) {
    return axis == 0 ? p.x : axis == 1 ? p.y : p.z;
}

VfResult view_ascii_slice(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view axis_name = "y";
    ChannelId channel = kBlocks;
    IBox box;
    bool given = false;
    if (!check_keys(p, {"axis", "layer", "box", "channel"}, error) ||
        !params::get_str(p, "axis", &axis_name, error, false) || !get_channel(e, p, &channel, error) ||
        !get_box(p, INT64_MAX, &box, error, &given)) {
        return VF_ERR_INVALID_ARG;
    }
    if (axis_name != "x" && axis_name != "y" && axis_name != "z") {
        *error = "'axis' must be \"x\", \"y\" or \"z\"";
        return VF_ERR_INVALID_ARG;
    }
    yyjson_val* lv = params::get(p, "layer");
    if (!lv || !yyjson_is_int(lv) || yyjson_get_sint(lv) < -voxel::kCoordLimit ||
        yyjson_get_sint(lv) >= voxel::kCoordLimit) {
        *error = "missing or invalid 'layer': the coordinate of the slice along 'axis' (integer)";
        return VF_ERR_INVALID_ARG;
    }
    const i32 axis = axis_name[0] - 'x';
    const model::ViewAxes view = model::slice_axes(axis);
    if (!given) {
        box = loaded_bounds(e.voxels.world);
        if (box.empty()) {
            *error = "the world has no loaded chunks (world.create_chunks)";
            return VF_ERR_NOT_LOADED;
        }
    }
    const i32 layer = static_cast<i32>(yyjson_get_sint(lv));
    axis_of(box.min, axis) = axis_of(box.max, axis) = layer;
    IVec3 size = box.size();
    const i32 width = axis_of(size, view.col_axis), height = axis_of(size, view.row_axis);
    if (width > kMaxSliceSide || height > kMaxSliceSide) {
        *error = std::format("the slice is {}x{}, the limit is {} per side: give a smaller 'box'", width,
                             height, kMaxSliceSide);
        return VF_ERR_INVALID_ARG;
    }
    IVec3 origin = box.min;
    if (view.col_dir < 0) {
        axis_of(origin, view.col_axis) = axis_of(box.max, view.col_axis);
    }
    if (view.row_dir < 0) {
        axis_of(origin, view.row_axis) = axis_of(box.max, view.row_axis);
    }

    // What each cell shows: a voxel type for core:blocks (states of a type look alike), else a value.
    constexpr i64 kUnloaded = -1;
    std::vector<i64> cells(static_cast<usize>(width) * static_cast<usize>(height), kUnloaded);
    std::map<i64, u64> counts;
    for (i32 row = 0; row < height; ++row) {
        for (i32 col = 0; col < width; ++col) {
            IVec3 v = origin;
            axis_of(v, view.col_axis) += col * view.col_dir;
            axis_of(v, view.row_axis) += row * view.row_dir;
            u32 value = 0;
            if (e.voxels.world.get(v, channel, &value)) {
                const i64 cell = channel == kBlocks
                                     ? &e.voxels.registry.type_of(static_cast<world::VoxelState>(value)) -
                                           e.voxels.registry.types().data()
                                     : static_cast<i64>(value);
                cells[static_cast<usize>(row) * static_cast<usize>(width) + static_cast<usize>(col)] = cell;
                ++counts[cell];
            }
        }
    }
    // Symbols: '.' is the default (air), ' ' not loaded; types keep their own symbol unless an
    // earlier type of the picture took it.
    const i64 background =
        channel == kBlocks ? 0 : static_cast<i64>(e.voxels.channels[channel].default_value);
    std::string used = " .?";
    std::map<i64, char> symbols{{kUnloaded, ' '}, {background, '.'}};
    if (channel == kBlocks) {
        for (const auto& [cell, n] : counts) {
            const char c = e.voxels.registry.types()[static_cast<usize>(cell)].ascii;
            if (cell != background && used.find(c) == std::string::npos) {
                symbols[cell] = c;
                used += c;
            }
        }
    }
    bool overflow = false;
    for (const auto& [cell, n] : counts) {
        if (symbols.contains(cell)) {
            continue;
        }
        const usize free = kSliceChars.find_first_not_of(used);
        overflow = overflow || free == std::string_view::npos;
        symbols[cell] = free == std::string_view::npos ? '?' : kSliceChars[free];
        used += symbols[cell];
    }

    out.begin_object();
    out.key("axis");
    out.string(axis_name);
    out.key("layer");
    out.i64(layer);
    out.key("orientation");
    out.string(model::describe_axes(view));
    out.key("origin"); // of the top-left cell
    write_vec3(out, origin);
    out.key("width");
    out.i64(width);
    out.key("height");
    out.i64(height);
    out.key("rows");
    out.begin_array();
    for (i32 row = 0; row < height; ++row) {
        std::string line;
        for (i32 col = 0; col < width; ++col) {
            line +=
                symbols[cells[static_cast<usize>(row) * static_cast<usize>(width) + static_cast<usize>(col)]];
        }
        out.string(line);
    }
    out.end_array();
    out.key("legend");
    out.begin_array();
    for (const auto& [cell, n] : counts) {
        out.begin_object();
        out.key("char");
        out.string(std::string_view(&symbols[cell], 1));
        if (channel == kBlocks) {
            out.key("type");
            out.string(e.voxels.registry.types()[static_cast<usize>(cell)].name);
        } else {
            out.key("value");
            out.i64(cell);
        }
        out.key("count");
        out.u64(n);
        out.end_object();
    }
    out.end_array();
    out.key("legend_overflow");
    out.boolean(overflow);
    out.end_object();
    return VF_OK;
}

constexpr const char* kNoParams = R"({"type":"object","properties":{},"additionalProperties":false})";
constexpr u32 kEdit = VF_CMD_FLAG_AI_EXPOSED | VF_CMD_FLAG_DEV_ONLY | VF_CMD_FLAG_CHEAT;

#define VF_BOX_SCHEMA                                                                                        \
    R"("box":{"type":"array","description":"[[min x, y, z], [max x, y, z]], max exclusive","items":{"type":"array","items":{"type":"integer"},"minItems":3,"maxItems":3},"minItems":2,"maxItems":2})"
#define VF_CHANNEL_SCHEMA                                                                                    \
    R"("channel":{"type":"string","default":"core:blocks","description":"voxel channel, see world.stats"})"
#define VF_VALUE_SCHEMA                                                                                      \
    R"("state":{"type":"string","description":"core:blocks: voxel state, e.g. \"core:granite\" or \"core:log[axis=x]\""},"value":{"type":"integer","minimum":0,"description":"other channels: the value"})"

} // namespace

void register_world_commands(VfEngine& e) {
    const NativeCommandDesc
        list[] =
            {
                {"world.create", CmdKind::Command, kEdit,
                 "Replaces the voxel world by a new one: empty, filled on demand by a terrain "
                 "(world.generate, "
                 "world.interest.set). Without 'terrain' nothing is generated. Unsaved voxels are lost. "
                 "Entities and resources stay, unless fresh: true: then all entities go, the resources of "
                 "the game "
                 "are as at the start and the ticks count from 0, as for a new game.",
                 R"({"type":"object","properties":{"terrain":{"type":"string","description":"terrain of a content pack, e.g. \"core:hills\", see world.terrains"},"seed":{"type":"integer","minimum":0,"description":"default: the seed of the engine"},"fresh":{"type":"boolean","default":false,"description":"no entities, no progress of the old world"},"keep":{"type":"array","items":{"type":"string"},"description":"fresh: resources that stay"}},"additionalProperties":false})",
                 world_create},
                {"world.generate", CmdKind::Command, kEdit,
                 "Loads the chunks (32^3) that a box touches now, from the terrain of the world; loaded "
                 "chunks stay "
                 "as "
                 "they are. At most 131072 chunks per call.",
                 R"({"type":"object","properties":{)" VF_BOX_SCHEMA
                 R"(},"required":["box"],"additionalProperties":false})",
                 world_generate},
                {"world.interest.set", CmdKind::Command, kEdit,
                 "Adds or moves a source of interest: chunks around it are loaded while the simulation "
                 "ticks, "
                 "nearest "
                 "first, and chunks that no source wants are unloaded (edited ones are kept aside with "
                 "their "
                 "contents). Without sources nothing is loaded or unloaded by itself. With 'entity' "
                 "instead of 'pos' the "
                 "source goes with that entity and ends with it.",
                 R"({"type":"object","properties":{"name":{"type":"string","minLength":1,"maxLength":64},"pos":{"type":"array","items":{"type":"integer"},"minItems":3,"maxItems":3,"description":"voxel"},"radius":{"type":"integer","minimum":0,"maximum":64,"default":8,"description":"horizontal, in chunks"},"height":{"type":"integer","minimum":0,"maximum":64,"default":4,"description":"up and down, in chunks"},"entity":{"type":"integer","description":"instead of pos: the source follows it"}},"required":["name"],"additionalProperties":false})",
                 world_interest_set},
                {"world.interest.remove", CmdKind::Command, kEdit, "Removes a source of interest.",
                 R"({"type":"object","properties":{"name":{"type":"string"}},"required":["name"],"additionalProperties":false})",
                 world_interest_remove},
                {"world.stream_status", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
                 "Terrain and seed of the world, sources of interest, loaded, parked (edited, out of "
                 "interest) and "
                 "requested chunks. idle: every wanted chunk is loaded.",
                 kNoParams, world_stream_status},
                {"world.biome", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
                 "The biome at 'pos' (y does not matter) and the height of the ground there; with 'find': "
                 "of the nearest place with that biome. Nothing has to be loaded.",
                 R"({"type":"object","properties":{"pos":{"type":"array","items":{"type":"integer"},"minItems":3,"maxItems":3},"find":{"type":"string"}},"required":["pos"],"additionalProperties":false})",
                 world_biome},
                {"world.terrains", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
                 "Terrains of the loaded content packs (<pack>/worldgen/*.toml).", kNoParams, world_terrains},
                {"world.create_chunks", CmdKind::Command, kEdit,
                 "Loads the chunks (32^3) that a box touches, filled with air; loaded chunks stay as "
                 "they are. "
                 "Voxels can be edited only in loaded chunks. At most 131072 chunks per call.",
                 R"({"type":"object","properties":{)" VF_BOX_SCHEMA
                 R"(},"required":["box"],"additionalProperties":false})",
                 world_create_chunks},
                {"world.fill_box", CmdKind::Command, kEdit,
                 "Fills a box with one voxel state (or a value of another channel). Returns how many "
                 "voxels "
                 "changed. Fails without changes if a part of the box is not loaded.",
                 R"({"type":"object","properties":{)" VF_BOX_SCHEMA "," VF_VALUE_SCHEMA "," VF_CHANNEL_SCHEMA
                 R"(},"required":["box"],"additionalProperties":false})",
                 world_fill_box},
                {"world.set_voxels", CmdKind::Command, kEdit,
                 "Writes single voxels, up to 65536 per call; the last write of a voxel wins. Returns "
                 "how many "
                 "writes changed a voxel. Fails without changes if a voxel is not loaded.",
                 R"({"type":"object","properties":{"voxels":{"type":"array","minItems":1,"maxItems":65536,"items":{"type":"object","properties":{"pos":{"type":"array","items":{"type":"integer"},"minItems":3,"maxItems":3},)" VF_VALUE_SCHEMA
                 R"(},"required":["pos"],"additionalProperties":false}},)" VF_CHANNEL_SCHEMA
                 R"(},"required":["voxels"],"additionalProperties":false})",
                 world_set_voxels},
                {"world.place", CmdKind::Command, kEdit,
                 "Places one block the way a person would: turned by the `orient` rules of its type "
                 "(properties "
                 "written in 'state' stay), doors with both halves, then the neighbours connect. look: "
                 "the "
                 "horizontal "
                 "direction the person looks in; face: the side of the block that was clicked; hit_y: "
                 "how high on "
                 "it. "
                 "Returns the state the block got, 'changed' and 'settled' (voxels the neighbour rules "
                 "changed).",
                 R"({"type":"object","properties":{"pos":{"type":"array","items":{"type":"integer"},"minItems":3,"maxItems":3},"state":{"type":"string","description":"e.g. \"core:oak_door\""},"look":{"type":"string","enum":["north","east","south","west"],"default":"north"},"face":{"type":"string","enum":["north","east","south","west","up","down"],"default":"up"},"hit_y":{"type":"number","minimum":0,"maximum":1,"default":0}},"required":["pos","state"],"additionalProperties":false})",
                 world_place},
                {"world.use", CmdKind::Command, kEdit,
                 "Uses a block the way a hand would: opens or closes a door (both halves), a gate, a hatch. "
                 "What it "
                 "switches is 'interact' of the type in voxels/*.toml. Returns the new state.",
                 R"({"type":"object","properties":{"pos":{"type":"array","items":{"type":"integer"},"minItems":3,"maxItems":3}},"required":["pos"],"additionalProperties":false})",
                 world_use},
                {"world.save", CmdKind::Command, kEdit,
                 "Saves the world into a folder: voxels, entities with core:persistent (awake and asleep), "
                 "resources of the game, tick and seed. After the first time only changed chunks "
                 "are written. "
                 "Without 'path' saves where the world was saved or loaded last. An interrupted save "
                 "leaves the "
                 "previous one intact. background: true returns at once, see world.save_status. left_out: "
                 "living entities without core:persistent, they are not part of the world. Events on their "
                 "way are not saved.",
                 R"({"type":"object","properties":{"path":{"type":"string","description":"folder of the save, e.g. \"saves/my_world\""},"overwrite":{"type":"boolean","default":false,"description":"replace another save in this folder"},"background":{"type":"boolean","default":false}},"additionalProperties":false})",
                 world_save},
                {"world.load", CmdKind::Command, kEdit,
                 "Replaces the world by a save: voxels, all entities, resources, tick and seed; on any "
                 "error the running world stays. Entities get new ids and keep their numbers. Fields of "
                 "resources set by content packs or saved by resource.save keep their values. Sources of "
                 "interest are not part of a save. An old save with voxels only (entities: null) leaves "
                 "the rest as it is. Voxel subscribers get no changes for it.",
                 R"({"type":"object","properties":{"path":{"type":"string","description":"folder of the save"},"allow_missing":{"type":"boolean","default":false,"description":"drop channels, components and resources that are not loaded instead of failing. Voxel states that the content does not have never fail: they stay as placeholders under their names, see 'lost' in the answer"}},"required":["path"],"additionalProperties":false})", world_load},
                {"world.grow", CmdKind::Command, kEdit,
                 "The blocks in the box live through that many seconds at once (rules 'changes' of the "
                 "types): "
                 "plants grow, leaves without a log fall. What needs changing neighbours, spreading and "
                 "fire, "
                 "does not happen.",
                 R"({"type":"object","properties":{"box":{"type":"array","description":"[[min], [max]], max exclusive"},"seconds":{"type":"number","description":"up to 86400"}},"required":["box","seconds"],"additionalProperties":false})",
                 world_grow},
                {"world.growth", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
                 "Living blocks: chunks that have some, their beats (one every 32 ticks) and changes so far, "
                 "structures grown and those that had no room.",
                 kNoParams, world_growth},
                {"world.autosave", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
                 "Saves the world by itself, in the background: every `seconds` of the world (the time of a "
                 "pause does not count; 0: off) and with on_exit when the engine closes. Goes to the folder "
                 "the world was saved to or loaded from last; a world without one is not saved. Off at the "
                 "start. Without params returns the current state.",
                 R"({"type":"object","properties":{"seconds":{"type":"integer","minimum":0,"maximum":86400,"description":"0: off, otherwise at least 5"},"on_exit":{"type":"boolean"}},"additionalProperties":false})",
                 world_autosave},
                {"world.save_status", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
                 "The folder of the world, the number of unsaved chunks, whether a background save runs "
                 "and how "
                 "the last save ended.",
                 kNoParams, world_save_status},
                {"world.get_voxels", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
                 "Voxels of a box (up to 2^18) that differ from the channel default (air), ordered by y, "
                 "z, x. "
                 "`loaded` is false if a part of the box is not loaded.",
                 R"({"type":"object","properties":{)" VF_BOX_SCHEMA "," VF_CHANNEL_SCHEMA
                 R"(,"limit":{"type":"integer","minimum":1,"maximum":65536,"default":1000}},"required":["box"],"additionalProperties":false})",
                 world_get_voxels},
                {"world.find_voxels", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
                 "Counts voxels of a type (any state) or of one exact state in a box or in the whole "
                 "loaded world. "
                 "Returns `count`, their `bounds` and the first `limit` positions.",
                 R"({"type":"object","properties":{"type":{"type":"string","description":"voxel type, e.g. \"core:log\""},"state":{"type":"string","description":"exact state; omitted properties take their defaults"},)" VF_BOX_SCHEMA
                 R"(,"limit":{"type":"integer","minimum":0,"maximum":65536,"default":100}},"additionalProperties":false})",
                 world_find_voxels},
                {"world.raycast", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
                 "First voxel on a ray that is neither air nor fluid, with the face the ray enters. "
                 "Chunks that "
                 "are not loaded count as air.",
                 R"({"type":"object","properties":{"origin":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"dir":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3,"description":"direction, any length"},"max_distance":{"type":"number","exclusiveMinimum":0,"maximum":4096,"default":256}},"required":["origin","dir"],"additionalProperties":false})",
                 world_raycast},
                {"world.stats", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
                 "Loaded chunks and their bounds, memory, non-air voxels, edit counters and the voxel "
                 "channels.",
                 kNoParams, world_stats},
                {"world.voxel_types", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
                 "Voxel types of the loaded content packs with their properties, flags and slice "
                 "symbols.",
                 R"({"type":"object","properties":{"prefix":{"type":"string","description":"only names starting with this, e.g. \"core:\""}},"additionalProperties":false})",
                 world_voxel_types},
                {"view.ascii_slice", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
                 "One layer of the world as text, a character per voxel: '.' air, ' ' not loaded, the "
                 "legend "
                 "explains the rest. Axis y (default) is the top view, z the front view, x the right "
                 "view. "
                 "Another channel shows its values. Default region: all loaded chunks.",
                 R"({"type":"object","properties":{"layer":{"type":"integer","description":"coordinate of the slice along the axis"},"axis":{"type":"string","enum":["x","y","z"],"default":"y"},)" VF_BOX_SCHEMA
                 "," VF_CHANNEL_SCHEMA R"(},"required":["layer"],"additionalProperties":false})",
                 view_ascii_slice},
            };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
