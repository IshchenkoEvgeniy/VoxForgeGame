// Ways over the blocks: nav.path, nav.status (docs/architecture/06, "Навигация"; ADR-078).
#include "app/engine.h"
#include "command/commands.h"
#include "command/params.h"

#include <cmath>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

bool get_pos(yyjson_val* p, const char* key, VfDVec3* to, std::string* error) {
    yyjson_val* v = params::get(p, key);
    f64 x[3] = {};
    bool ok = yyjson_is_arr(v) && yyjson_arr_size(v) == 3;
    for (usize i = 0; ok && i < 3; ++i) {
        yyjson_val* n = yyjson_arr_get(v, i);
        ok = yyjson_is_num(n) && std::abs(yyjson_get_num(n)) < 1e9;
        x[i] = ok ? yyjson_get_num(n) : 0;
    }
    if (!ok) {
        *error = std::format("'{}' must be [x, y, z]", key);
    }
    *to = {x[0], x[1], x[2]};
    return ok;
}

void write_path(JsonWriter& out, const std::vector<nav::Point>& path, usize from) {
    constexpr const char* kKinds[] = {"walk", "jump", "drop", "climb"};
    out.key("path");
    out.begin_array();
    for (usize i = from; i < path.size() && i < from + 256; ++i) {
        const VfDVec3 at = path[i].pos();
        out.begin_object();
        out.key("pos");
        out.begin_array();
        for (const f64 v : {at.x, at.y, at.z}) {
            out.f64(std::round(v * 1e3) / 1e3);
        }
        out.end_array();
        if (path[i].kind != nav::Kind::Walk) {
            out.key("by");
            out.string(kKinds[static_cast<usize>(path[i].kind)]);
        }
        out.end_object();
    }
    out.end_array();
}

VfResult nav_path(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    VfDVec3 from{}, to{};
    if (!params::check_keys(p, {"from", "to", "near", "width", "height", "step", "jump", "drop", "climb"},
                            error) ||
        !get_pos(p, "from", &from, error) || !get_pos(p, "to", &to, error)) {
        return VF_ERR_INVALID_ARG;
    }
    nav::Walker w;
    f32 near = 0.5f;
    const struct {
        const char* key;
        f32 lo, hi;
        f32* to;
    } numbers[] = {{"near", 0.1f, 64, &near}, {"width", 0.1f, 4, &w.width}, {"height", 0.1f, 8, &w.height},
                   {"step", 0, 1, &w.step},   {"jump", 0, 1.25f, &w.jump},  {"drop", 0, 16, &w.drop}};
    for (const auto& n : numbers) {
        if (yyjson_val* v = params::get(p, n.key)) {
            const f64 x = yyjson_is_num(v) ? yyjson_get_num(v) : NAN;
            if (!(x >= static_cast<f64>(n.lo) && x <= static_cast<f64>(n.hi))) {
                *error = std::format("'{}' must be a number {}..{}", n.key, n.lo, n.hi);
                return VF_ERR_INVALID_ARG;
            }
            *n.to = static_cast<f32>(x);
        }
    }
    if (!params::get_bool(p, "climb", true, &w.climb, error)) {
        return VF_ERR_INVALID_ARG;
    }
    nav::Search s;
    s.start(w, from, to, near);
    world::Cells cells(e.voxels.world, e.voxels.registry, e.voxels.blocks.collision());
    const nav::Found f = s.run(cells, nav::Search::kMaxNodes);
    out.begin_object();
    out.key("found");
    out.string(f == nav::Found::Path ? "path" : f == nav::Found::Nearest ? "nearest" : "none");
    out.key("looked_at");
    out.u64(s.looked_at());
    out.key("points");
    out.u64(s.path().size());
    write_path(out, s.path(), 0);
    out.end_object();
    return VF_OK;
}

VfResult nav_status(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    u64 id = 0;
    if (!params::check_keys(p, {"entity"}, error) ||
        !params::get_u64(p, "entity", 0, 0, ~u64{0}, &id, error)) {
        return VF_ERR_INVALID_ARG;
    }
    const WalkRuntime& r = e.walk;
    if (id != 0) {
        const auto* w = e.world.alive(id)
                            ? static_cast<const VfWalk*>(e.world.get(id, *e.world.component(e.entities.walk)))
                            : nullptr;
        if (!w) {
            *error = std::format("entity {} is not there or has no core:walk", id);
            return VF_ERR_NOT_FOUND;
        }
        const auto it = r.movers.find(id);
        out.begin_object();
        out.key("state");
        out.string(walk_state_name(w->state));
        out.key("failed");
        out.u64(it != r.movers.end() ? it->second.failed : 0);
        out.key("searching");
        out.boolean(it != r.movers.end() && it->second.queued);
        if (it != r.movers.end()) {
            write_path(out, it->second.path, it->second.next);
        }
        out.end_object();
        return VF_OK;
    }
    u64 states[VF_WALK_NO_WAY + 1] = {};
    e.world.query_each(e.entities.q_walkers, [&](const VfEntity*, u32 count, void* const* columns) {
        for (u32 i = 0; i < count; ++i) {
            ++states[std::min(static_cast<const VfWalk*>(columns[0])[i].state, VF_WALK_NO_WAY)];
        }
    });
    out.begin_object();
    for (u32 i = 0; i <= VF_WALK_NO_WAY; ++i) {
        out.key(walk_state_name(i));
        out.u64(states[i]);
    }
    out.key("queue");
    out.u64(r.queue.size() + r.running.size());
    out.key("searches");
    out.u64(r.searches);
    out.key("looked_at");
    out.u64(r.looked_at);
    out.end_object();
    return VF_OK;
}

} // namespace

void register_nav_commands(VfEngine& e) {
    const NativeCommandDesc list[] = {
        {"nav.path", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "The way over the blocks for a body: points in the middles of cells, how it gets there if not by "
         "walking "
         "(jump, drop, climb). found: path, nearest (the goal cannot be reached: to the closest place) or "
         "none. "
         "At most 256 points are listed, 'points' counts all.",
         R"({"type":"object","properties":{"from":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"to":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"near":{"type":"number","default":0.5},"width":{"type":"number","default":0.6},"height":{"type":"number","default":1.8},"step":{"type":"number","default":0.6},"jump":{"type":"number","minimum":0,"maximum":1.25,"default":1.1},"drop":{"type":"number","default":3},"climb":{"type":"boolean","default":true}},"required":["from","to"],"additionalProperties":false})",
         nav_path},
        {"nav.status", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Entities with core:walk: how many are idle, searching, walking, arrived or without a way; searches "
         "that "
         "wait or run, and how many cells all searches looked at. entity: the state and the rest of its "
         "path.",
         R"({"type":"object","properties":{"entity":{"type":"integer","minimum":1}},"additionalProperties":false})",
         nav_status},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
