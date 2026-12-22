// Bodies and rays: physics.raycast, physics.shape (ADR-057).
#include "app/engine.h"
#include "app/physics.h"
#include "command/commands.h"
#include "command/params.h"
#include "voxel/volume.h"

#include <cmath>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

bool get_vec(yyjson_val* p, const char* key, f64 out[3], bool* given, std::string* error) {
    yyjson_val* v = params::get(p, key);
    *given = v != nullptr;
    if (!v) {
        return true;
    }
    bool ok = yyjson_is_arr(v) && yyjson_arr_size(v) == 3;
    for (usize i = 0; ok && i < 3; ++i) {
        yyjson_val* n = yyjson_arr_get(v, i);
        ok = yyjson_is_num(n) && std::abs(yyjson_get_num(n)) < static_cast<f64>(voxel::kCoordLimit);
        out[i] = ok ? yyjson_get_num(n) : 0;
    }
    if (!ok) {
        *error = std::format("'{}' must be [x, y, z]", key);
    }
    return ok;
}

void write_vec(JsonWriter& out, const char* key, f64 x, f64 y, f64 z) {
    out.key(key);
    out.begin_array();
    out.f64(x);
    out.f64(y);
    out.f64(z);
    out.end_array();
}

VfResult raycast(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    f64 pos[3] = {}, dir[3] = {};
    bool has_pos = false, has_dir = false, blocks = true, entities = true;
    u64 who = 0;
    if (!params::check_keys(p, {"entity", "pos", "dir", "max", "blocks", "entities"}, error) ||
        !params::get_u64(p, "entity", 0, 0, ~u64{0}, &who, error) ||
        !get_vec(p, "pos", pos, &has_pos, error) || !get_vec(p, "dir", dir, &has_dir, error) ||
        !params::get_bool(p, "blocks", true, &blocks, error) ||
        !params::get_bool(p, "entities", true, &entities, error)) {
        return VF_ERR_INVALID_ARG;
    }
    VfRayQuery q{};
    q.max = 5;
    q.ignore = who;
    q.flags = (blocks ? VF_RAY_BLOCKS : 0u) | (entities ? VF_RAY_ENTITIES : 0u);
    if (yyjson_val* m = params::get(p, "max")) {
        q.max = yyjson_is_num(m) ? static_cast<f32>(yyjson_get_num(m)) : -1.0f;
        if (!(q.max >= 0 && q.max <= VF_RAY_MAX_DISTANCE)) {
            *error = "'max' must be 0..256";
            return VF_ERR_INVALID_ARG;
        }
    }
    if (who != 0) {
        const EntityRuntime& r = e.entities;
        const bool alive = e.world.alive(who);
        const auto* t =
            alive ? static_cast<const VfTransform*>(e.world.get(who, *e.world.component(r.transform)))
                  : nullptr;
        const auto* l =
            alive ? static_cast<const VfLook*>(e.world.get(who, *e.world.component(r.look))) : nullptr;
        if (!t || (!l && (!has_pos || !has_dir))) {
            *error = std::format("entity {} is not there or has no core:transform and core:look", who);
            return VF_ERR_NOT_FOUND;
        }
        if (!has_pos) {
            pos[0] = t->pos.x;
            pos[1] = t->pos.y + static_cast<f64>(l->eye);
            pos[2] = t->pos.z;
        }
        if (!has_dir) {
            const VfVec3 d = look_direction(l->yaw, l->pitch);
            dir[0] = static_cast<f64>(d.x);
            dir[1] = static_cast<f64>(d.y);
            dir[2] = static_cast<f64>(d.z);
        }
    } else if (!has_pos || !has_dir) {
        *error = "give 'entity' (looks along its core:look) or 'pos' and 'dir'";
        return VF_ERR_INVALID_ARG;
    }
    const f64 len = std::sqrt(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]);
    if (!(len > 0)) {
        *error = "'dir' must not be zero";
        return VF_ERR_INVALID_ARG;
    }
    q.origin = {pos[0], pos[1], pos[2]};
    q.dir = {static_cast<f32>(dir[0] / len), static_cast<f32>(dir[1] / len), static_cast<f32>(dir[2] / len)};
    index_entities(e);
    VfRayHit h;
    cast_ray(e, q, &h);
    constexpr const char* kKinds[] = {"none", "block", "entity"};
    constexpr const char* kFaces[] = {"+x", "-x", "+y", "-y", "+z", "-z", "inside"};
    out.begin_object();
    out.key("hit");
    out.string(kKinds[h.kind]);
    if (h.kind != VF_RAY_HIT_NONE) {
        const f64 d = static_cast<f64>(h.distance);
        out.key("distance");
        out.f64(d);
        out.key("face");
        out.string(kFaces[h.face]);
        write_vec(out, "point", pos[0] + dir[0] / len * d, pos[1] + dir[1] / len * d,
                  pos[2] + dir[2] / len * d);
    }
    if (h.kind == VF_RAY_HIT_BLOCK) {
        out.key("voxel");
        out.begin_array();
        out.i64(h.voxel.x);
        out.i64(h.voxel.y);
        out.i64(h.voxel.z);
        out.end_array();
        out.key("state");
        out.string(e.voxels.registry.state_name(h.state));
    } else if (h.kind == VF_RAY_HIT_ENTITY) {
        out.key("entity");
        out.u64(h.entity);
    }
    out.end_object();
    return VF_OK;
}

VfResult shape(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view name;
    if (!params::check_keys(p, {"state"}, error) || !params::get_str(p, "state", &name, error, true)) {
        return VF_ERR_INVALID_ARG;
    }
    world::VoxelState state = 0;
    if (!e.voxels.registry.find_state(name, &state, error)) {
        return VF_ERR_NOT_FOUND;
    }
    const world::CollisionShapes& shapes = e.voxels.blocks.collision();
    const auto boxes = [&](const char* key, std::span<const world::ShapeBox> list) {
        out.key(key);
        out.begin_array();
        for (const world::ShapeBox& b : list) {
            out.begin_array();
            for (const auto* v : {b.lo, b.hi}) {
                out.begin_array();
                for (u32 a = 0; a < 3; ++a) {
                    out.f64(static_cast<f64>(v[a]));
                }
                out.end_array();
            }
            out.end_array();
        }
        out.end_array();
    };
    out.begin_object();
    out.key("state");
    out.string(e.voxels.registry.state_name(state));
    boxes("solid", shapes.solid(state));
    boxes("outline", shapes.outline(state));
    out.key("climbable");
    out.boolean((e.voxels.registry.flags(state) & world::kVoxelClimbable) != 0);
    out.end_object();
    return VF_OK;
}

} // namespace

void register_physics_commands(VfEngine& e) {
    const NativeCommandDesc list[] = {
        {"physics.raycast", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "The first thing along a ray: a block by its real shape (over a slab, through an open door) or an "
         "entity with a core:body. From the eye of an entity along its core:look, or from pos along dir. "
         "Returns hit (none, block, entity), distance, the face it came through, point.",
         R"({"type":"object","properties":{"entity":{"type":"integer","minimum":0,"description":"who looks; it does not see itself"},"pos":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"dir":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"max":{"type":"number","minimum":0,"maximum":256,"default":5,"description":"metres"},"blocks":{"type":"boolean","default":true},"entities":{"type":"boolean","default":true}},"additionalProperties":false})",
         raycast},
        {"physics.shape", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "What a voxel state is to a core:body (solid) and to a ray (outline): boxes [[min], [max]] in "
         "blocks. A fence is 1.5 high to a body.",
         R"({"type":"object","properties":{"state":{"type":"string","description":"nature:oak_slab[half=top]"}},"required":["state"],"additionalProperties":false})",
         shape},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
