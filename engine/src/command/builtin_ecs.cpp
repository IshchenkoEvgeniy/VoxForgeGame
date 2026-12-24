// Built-in ECS commands and queries: ecs.*, entity.*, world.hash.
// docs/architecture/09-ai-integration.md ("Базовый набор инструментов", group ECS).
#include "app/engine.h"
#include "command/commands.h"
#include "command/params.h"
#include "ecs/world.h"

#include <algorithm>
#include <cstring>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

using params::check_keys;

constexpr u64 kMaxQueryLimit = 10'000;
constexpr u64 kMaxSpawnCount = 100'000;
constexpr usize kMaxQueryTerms = 30; // flecs FLECS_TERM_COUNT_MAX minus the engine's entity tag

const char* kNotFoundHint = " (see ecs.components)";

// Reads an array of component names into entries. `what` names the parameter in errors.
bool parse_components(const VfEngine& e, yyjson_val* p, const char* key,
                      std::vector<const ecs::ComponentEntry*>* out, std::string* error) {
    yyjson_val* arr = params::get(p, key);
    if (!arr) {
        return true;
    }
    if (!yyjson_is_arr(arr)) {
        *error = std::format("'{}' must be an array of component names", key);
        return false;
    }
    size_t idx, max;
    yyjson_val* v;
    yyjson_arr_foreach(arr, idx, max, v) {
        if (!yyjson_is_str(v)) {
            *error = std::format("'{}' must contain only strings", key);
            return false;
        }
        const std::string_view name(yyjson_get_str(v), yyjson_get_len(v));
        const ecs::ComponentEntry* c = e.world.find_component(name);
        if (!c) {
            *error = std::format("unknown component '{}'{}", name, kNotFoundHint);
            return false;
        }
        if (std::find(out->begin(), out->end(), c) == out->end()) {
            out->push_back(c);
        }
    }
    return true;
}

bool parse_entity(const VfEngine& e, yyjson_val* p, const char* key, VfEntity* out, std::string* error,
                  bool must_be_alive = true) {
    yyjson_val* v = params::get(p, key);
    if (!v) {
        *error = std::format("missing required parameter '{}'", key);
        return false;
    }
    if (!yyjson_is_uint(v) || yyjson_get_uint(v) == 0) {
        *error = std::format("'{}' must be an entity id (positive integer)", key);
        return false;
    }
    *out = yyjson_get_uint(v);
    if (must_be_alive && !e.world.alive(*out)) {
        *error = std::format("entity {} is not alive", *out);
        return false;
    }
    return true;
}

void write_value(const ecs::ComponentEntry& c, const void* data, JsonWriter& out) {
    if (c.tag) {
        out.boolean(true);
    } else {
        reflect::encode_json(c.type, data, out);
    }
}

void write_entity(const VfEngine& e, VfEntity id, JsonWriter& out) {
    std::vector<ecs::ComponentValue> values;
    e.world.components_of(id, &values);
    out.begin_object();
    out.key("id");
    out.u64(id);
    out.key("components");
    out.begin_object();
    for (const ecs::ComponentValue& v : values) {
        out.key(v.component->type.name);
        write_value(*v.component, v.data, out);
    }
    out.end_object();
    out.end_object();
}

// Parses {"name": {fields} | true | null, ...} into decoded values. For a merge, absent fields keep
// the entity's current value (or the defaults if it lacks the component).
struct ParsedComponent {
    const ecs::ComponentEntry* component;
    std::vector<u8> value;
};

bool parse_component_values(const VfEngine& e, yyjson_val* obj, VfEntity merge_into,
                            std::vector<ParsedComponent>* out, std::string* error) {
    if (!obj || !yyjson_is_obj(obj)) {
        *error = "'components' must be an object: {\"<component>\": {<fields>}, ...}";
        return false;
    }
    size_t idx, max;
    yyjson_val *k, *v;
    yyjson_obj_foreach(obj, idx, max, k, v) {
        const std::string_view name(yyjson_get_str(k), yyjson_get_len(k));
        const ecs::ComponentEntry* c = e.world.find_component(name);
        if (!c) {
            *error = std::format("unknown component '{}'{}", name, kNotFoundHint);
            return false;
        }
        ParsedComponent pc{c, std::vector<u8>(c->type.size)};
        if (c->tag) {
            if (!yyjson_is_true(v) && !yyjson_is_null(v) && !(yyjson_is_obj(v) && yyjson_obj_size(v) == 0)) {
                *error = std::format("'{}' is a tag: give true, null or {{}}", name);
                return false;
            }
        } else if (!yyjson_is_null(v) && !yyjson_is_obj(v)) {
            *error = std::format("'{}' must be an object with fields (or null for defaults)", name);
            return false;
        } else {
            const void* current = merge_into != 0 ? e.world.get(merge_into, *c) : nullptr;
            bool ok;
            if (current) {
                std::memcpy(pc.value.data(), current, c->type.size);
                ok = reflect::decode_json_merge(c->type, yyjson_is_obj(v) ? v : nullptr, pc.value.data(),
                                                error);
            } else {
                ok = reflect::decode_json(c->type, yyjson_is_obj(v) ? v : nullptr, pc.value.data(), error);
            }
            if (!ok) {
                *error = std::format("'{}': {}", name, *error);
                return false;
            }
        }
        out->push_back(std::move(pc));
    }
    return true;
}

// ---- queries ----

VfResult ecs_components(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"schema"}, error))
        return VF_ERR_INVALID_ARG;
    bool schema = false;
    if (!params::get_bool(p, "schema", false, &schema, error))
        return VF_ERR_INVALID_ARG;
    out.begin_array();
    for (const ecs::ComponentEntry* c : e.world.components()) {
        u64 count = 0;
        const ecs::ComponentEntry* with[] = {c};
        e.world.each_table(with, 1, nullptr, 0, [&](const VfEntity*, u32 n, void* const*) { count += n; });
        out.begin_object();
        out.key("name");
        out.string(c->type.name);
        out.key("doc");
        out.string(c->type.doc);
        out.key("size");
        out.u64(c->type.size);
        out.key("tag");
        out.boolean(c->tag);
        out.key("saved");
        out.boolean((c->type.flags & VF_TYPE_FLAG_NO_SAVE) == 0);
        out.key("entities");
        out.u64(count);
        if (schema) {
            out.key("schema");
            reflect::write_json_schema(c->type, out);
        }
        out.end_object();
    }
    out.end_array();
    return VF_OK;
}

VfResult ecs_query(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"with", "without", "fields", "limit", "offset"}, error))
        return VF_ERR_INVALID_ARG;
    std::vector<const ecs::ComponentEntry*> with, without, fields;
    u64 limit = 0, offset = 0;
    if (!parse_components(e, p, "with", &with, error) ||
        !parse_components(e, p, "without", &without, error) ||
        !parse_components(e, p, "fields", &fields, error) ||
        !params::get_u64(p, "limit", 100, 1, kMaxQueryLimit, &limit, error) ||
        !params::get_u64(p, "offset", 0, 0, ~0ull, &offset, error)) {
        return VF_ERR_INVALID_ARG;
    }
    if (with.size() + without.size() > kMaxQueryTerms) {
        *error = std::format("at most {} components in 'with' and 'without' together", kMaxQueryTerms);
        return VF_ERR_INVALID_ARG;
    }
    const bool all_fields = params::get(p, "fields") == nullptr; // default: every component

    std::vector<VfEntity> ids;
    e.world.each_table(
        with.data(), static_cast<u32>(with.size()), without.data(), static_cast<u32>(without.size()),
        [&](const VfEntity* ents, u32 n, void* const*) { ids.insert(ids.end(), ents, ents + n); });
    std::sort(ids.begin(), ids.end()); // deterministic order: by entity id

    out.begin_object();
    out.key("total");
    out.u64(ids.size());
    out.key("offset");
    out.u64(offset);
    out.key("entities");
    out.begin_array();
    for (u64 i = offset; i < ids.size() && i < offset + limit; ++i) {
        if (all_fields) {
            write_entity(e, ids[i], out);
            continue;
        }
        out.begin_object();
        out.key("id");
        out.u64(ids[i]);
        out.key("components");
        out.begin_object();
        for (const ecs::ComponentEntry* c : fields) {
            if (e.world.has(ids[i], *c)) {
                out.key(c->type.name);
                write_value(*c, e.world.get(ids[i], *c), out);
            }
        }
        out.end_object();
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult entity_inspect(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"id"}, error))
        return VF_ERR_INVALID_ARG;
    VfEntity id = 0;
    if (!parse_entity(e, p, "id", &id, error)) {
        return error->starts_with("entity") ? VF_ERR_INVALID_HANDLE : VF_ERR_INVALID_ARG;
    }
    write_entity(e, id, out);
    return VF_OK;
}

VfResult world_hash(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    const ecs::EntityNames names = entity_names(e); // numbers: the same after world.load
    u64 h = e.world.hash(&names);
    // Game resources are world state too; engine-owned core:* resources (time, speed) are not.
    for (const ResourceEntry* r : e.resources.all()) {
        if (r->type.name.starts_with("core:") || (r->type.flags & VF_TYPE_FLAG_NO_SAVE)) {
            continue;
        }
        h = ecs::hash_bytes(r->type.name.data(), r->type.name.size(), h);
        h = ecs::hash_value(r->type, r->data, h, &names);
    }
    h = e.entities.sleep.hash(h);
    const worldgen::Terrain* terrain = e.voxels.streamer.terrain();
    const u64 land[] = {terrain ? terrain->fingerprint : 0, terrain ? e.voxels.streamer.seed() : 0};
    const u64 saved = e.voxels.world.hash(ecs::hash_bytes(land, sizeof(land), h), true);
    h = e.voxels.world.hash(h);
    out.begin_object();
    out.key("tick");
    out.u64(e.tick);
    out.key("hash");
    out.string(std::format("{:016x}", h)); // string: JSON numbers lose precision above 2^53
    out.key("saved"); // without generated chunks: equal before world.save and after world.load
    out.string(std::format("{:016x}", saved));
    out.key("entities");
    out.u64(e.world.entity_count());
    out.end_object();
    return VF_OK;
}

// ---- commands (journaled) ----

VfResult entity_spawn(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"components", "count"}, error))
        return VF_ERR_INVALID_ARG;
    u64 count = 0;
    if (!params::get_u64(p, "count", 1, 1, kMaxSpawnCount, &count, error))
        return VF_ERR_INVALID_ARG;
    std::vector<ParsedComponent> parsed;
    yyjson_val* comps = params::get(p, "components");
    if (comps && !parse_component_values(e, comps, 0, &parsed, error)) {
        return VF_ERR_VALIDATION;
    }
    if (parsed.size() > 31) {
        *error = "at most 31 components per spawn";
        return VF_ERR_INVALID_ARG;
    }
    // Every spawned entity gets the same values: repeat each value `count` times.
    std::vector<const ecs::ComponentEntry*> entries;
    std::vector<std::vector<u8>> columns;
    std::vector<const void*> data;
    for (const ParsedComponent& pc : parsed) {
        entries.push_back(pc.component);
        std::vector<u8>& col = columns.emplace_back(pc.value.size() * count);
        for (u64 i = 0; i < count; ++i) {
            std::copy(pc.value.begin(), pc.value.end(),
                      col.begin() + static_cast<std::ptrdiff_t>(i * pc.value.size()));
        }
    }
    for (std::vector<u8>& col : columns) {
        data.push_back(col.empty() ? nullptr : col.data());
    }
    std::vector<VfEntity> ids(count);
    e.world.create_with(static_cast<u32>(count), entries.data(), data.data(),
                        static_cast<u32>(entries.size()), ids.data());
    out.begin_object();
    out.key("ids");
    out.begin_array();
    for (VfEntity id : ids) {
        out.u64(id);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult entity_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"id", "components"}, error))
        return VF_ERR_INVALID_ARG;
    VfEntity id = 0;
    if (!parse_entity(e, p, "id", &id, error)) {
        return error->starts_with("entity") ? VF_ERR_INVALID_HANDLE : VF_ERR_INVALID_ARG;
    }
    std::vector<ParsedComponent> parsed;
    if (!parse_component_values(e, params::get(p, "components"), id, &parsed, error)) {
        return VF_ERR_VALIDATION;
    }
    for (const ParsedComponent& pc : parsed) {
        e.world.set(id, *pc.component, pc.value.data());
    }
    write_entity(e, id, out);
    return VF_OK;
}

VfResult entity_remove(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"id", "components"}, error))
        return VF_ERR_INVALID_ARG;
    VfEntity id = 0;
    if (!parse_entity(e, p, "id", &id, error)) {
        return error->starts_with("entity") ? VF_ERR_INVALID_HANDLE : VF_ERR_INVALID_ARG;
    }
    std::vector<const ecs::ComponentEntry*> comps;
    if (!params::get(p, "components")) {
        *error = "missing required parameter 'components'";
        return VF_ERR_INVALID_ARG;
    }
    if (!parse_components(e, p, "components", &comps, error))
        return VF_ERR_INVALID_ARG;
    for (const ecs::ComponentEntry* c : comps) {
        e.world.remove(id, *c);
    }
    write_entity(e, id, out);
    return VF_OK;
}

VfResult entity_destroy(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"ids"}, error))
        return VF_ERR_INVALID_ARG;
    yyjson_val* arr = params::get(p, "ids");
    if (!arr || !yyjson_is_arr(arr)) {
        *error = "'ids' must be an array of entity ids";
        return VF_ERR_INVALID_ARG;
    }
    u64 destroyed = 0, missing = 0;
    size_t idx, max;
    yyjson_val* v;
    yyjson_arr_foreach(arr, idx, max, v) {
        if (!yyjson_is_uint(v)) {
            *error = "'ids' must contain only entity ids (positive integers)";
            return VF_ERR_INVALID_ARG;
        }
        const VfEntity id = yyjson_get_uint(v);
        if (e.world.alive(id)) {
            e.world.destroy(id);
            ++destroyed;
        } else {
            ++missing; // destroy is idempotent
        }
    }
    out.begin_object();
    out.key("destroyed");
    out.u64(destroyed);
    out.key("not_alive");
    out.u64(missing);
    out.end_object();
    return VF_OK;
}

// ---- events ----

VfResult events_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"schema"}, error))
        return VF_ERR_INVALID_ARG;
    bool schema = false;
    if (!params::get_bool(p, "schema", false, &schema, error))
        return VF_ERR_INVALID_ARG;
    out.begin_array();
    for (const EventChannel* c : e.events.all()) {
        out.begin_object();
        out.key("name");
        out.string(c->type.name);
        out.key("doc");
        out.string(c->type.doc);
        out.key("size");
        out.u64(c->type.size);
        out.key("capacity");
        out.u64(c->capacity);
        out.key("retained");
        out.u64(c->count);
        out.key("sent_total");
        out.u64(c->sent_total);
        out.key("dropped_total");
        out.u64(c->dropped_total);
        if (schema) {
            out.key("schema");
            reflect::write_json_schema(c->type, out);
        }
        out.end_object();
    }
    out.end_array();
    return VF_OK;
}

EventChannel* parse_event(VfEngine& e, yyjson_val* p, std::string* error) {
    std::string_view name;
    if (!params::get_str(p, "name", &name, error, true)) {
        return nullptr;
    }
    EventChannel* c = e.events.find(name);
    if (!c) {
        *error = std::format("unknown event '{}' (see events.list)", name);
    }
    return c;
}

VfResult events_read(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"name", "limit"}, error))
        return VF_ERR_INVALID_ARG;
    u64 limit = 0;
    if (!params::get_u64(p, "limit", 100, 1, 10000, &limit, error))
        return VF_ERR_INVALID_ARG;
    const EventChannel* c = parse_event(e, p, error);
    if (!c)
        return VF_ERR_NOT_FOUND;
    // The newest `limit` events, oldest first, with the tick each was merged in.
    const u32 first = c->count > limit ? static_cast<u32>(c->count - limit) : 0;
    out.begin_object();
    out.key("name");
    out.string(c->type.name);
    out.key("retained");
    out.u64(c->count);
    out.key("events");
    out.begin_array();
    for (const EventChannel::Batch& b : c->batches) {
        for (u32 i = std::max(b.first, first); i < b.first + b.count; ++i) {
            out.begin_object();
            out.key("tick");
            out.u64(b.tick);
            out.key("value");
            reflect::encode_json(c->type, c->data.data() + static_cast<usize>(i) * c->type.size, out);
            out.end_object();
        }
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult events_send(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"name", "events"}, error))
        return VF_ERR_INVALID_ARG;
    EventChannel* c = parse_event(e, p, error);
    if (!c)
        return VF_ERR_NOT_FOUND;
    yyjson_val* arr = params::get(p, "events");
    if (!arr || !yyjson_is_arr(arr) || yyjson_arr_size(arr) == 0) {
        *error = "'events' must be a non-empty array of event objects ({} = defaults)";
        return VF_ERR_INVALID_ARG;
    }
    if (yyjson_arr_size(arr) > c->capacity) {
        *error = std::format("{} events exceed the capacity of '{}' ({} per tick)", yyjson_arr_size(arr),
                             c->type.name, c->capacity);
        return VF_ERR_INVALID_ARG;
    }
    std::vector<u8> data(yyjson_arr_size(arr) * c->type.size);
    size_t idx, max;
    yyjson_val* v;
    yyjson_arr_foreach(arr, idx, max, v) {
        u8* dst = data.data() + idx * c->type.size;
        reflect::init_defaults(c->type, dst);
        if (!yyjson_is_obj(v)) {
            *error = std::format("events[{}] must be an object", idx);
            return VF_ERR_INVALID_ARG;
        }
        std::string e2;
        if (!reflect::decode_json_merge(c->type, v, dst, &e2)) {
            *error = std::format("events[{}]: {}", idx, e2);
            return VF_ERR_INVALID_ARG;
        }
    }
    const u32 n = static_cast<u32>(yyjson_arr_size(arr));
    e.events.begin_merge(e.tick);
    const u32 taken = e.events.append(*c, data.data(), n);
    e.events.end_merge();
    out.begin_object();
    out.key("sent");
    out.u64(taken);
    out.key("dropped");
    out.u64(n - taken);
    out.end_object();
    return VF_OK;
}

constexpr const char* kNoParams = R"({"type":"object","properties":{},"additionalProperties":false})";
constexpr u32 kEdit = VF_CMD_FLAG_AI_EXPOSED | VF_CMD_FLAG_DEV_ONLY | VF_CMD_FLAG_CHEAT;

} // namespace

void register_ecs_commands(VfEngine& e) {
    const NativeCommandDesc list[] = {
        {"ecs.components", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Lists component types (engine and game) with size, tag flag and live entity count; with "
         "schema=true also their JSON Schema.",
         R"({"type":"object","properties":{"schema":{"type":"boolean","default":false}},"additionalProperties":false})",
         ecs_components},
        {"ecs.query", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Finds entities that have all `with` and none of `without` components, sorted by id. Returns "
         "`total` and a page (offset/limit) with the values of `fields` (default: all components).",
         R"({"type":"object","properties":{"with":{"type":"array","items":{"type":"string"},"description":"required components; empty = every entity"},"without":{"type":"array","items":{"type":"string"},"description":"excluded components"},"fields":{"type":"array","items":{"type":"string"},"description":"components whose values to return; default all"},"limit":{"type":"integer","minimum":1,"maximum":10000,"default":100},"offset":{"type":"integer","minimum":0,"default":0}},"additionalProperties":false})",
         ecs_query},
        {"entity.inspect", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "All components of one entity with their values (tags as true).",
         R"({"type":"object","properties":{"id":{"type":"integer","minimum":1,"description":"entity id"}},"required":["id"],"additionalProperties":false})",
         entity_inspect},
        {"events.list", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Lists event channels with capacity per tick, events retained (last two ticks) and totals sent "
         "and dropped; with schema=true also their JSON Schema.",
         R"({"type":"object","properties":{"schema":{"type":"boolean","default":false}},"additionalProperties":false})",
         events_list},
        {"events.read", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "The newest retained events of a channel (events live two ticks), oldest first, each with the "
         "tick it was sent in.",
         R"({"type":"object","properties":{"name":{"type":"string","description":"event type, e.g. mygame:died"},"limit":{"type":"integer","minimum":1,"maximum":10000,"default":100}},"required":["name"],"additionalProperties":false})",
         events_read},
        {"events.send", CmdKind::Command, kEdit,
         "Sends events as if a system had sent them (missing fields take defaults). Systems see them in "
         "their next run.",
         R"({"type":"object","properties":{"name":{"type":"string"},"events":{"type":"array","items":{"type":"object"},"minItems":1}},"required":["name","events"],"additionalProperties":false})",
         events_send},
        {"world.hash", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Deterministic hash of the world state (saved components of all entities, game resources and "
         "saved voxel channels, generated chunks included). `saved` covers what world.save keeps: without "
         "generated chunks, equal after world.load. "
         "Equal seeds and command journals must give equal hashes.",
         kNoParams, world_hash},
        {"entity.spawn", CmdKind::Command, kEdit,
         "Creates `count` entities with the given components (missing fields take defaults). Returns their "
         "ids.",
         R"({"type":"object","properties":{"components":{"type":"object","description":"{\"<component>\": {<fields>} | null (defaults) | true (tag)}"},"count":{"type":"integer","minimum":1,"maximum":100000,"default":1}},"additionalProperties":false})",
         entity_spawn},
        {"entity.set", CmdKind::Command, kEdit,
         "Adds components to an entity or changes fields of existing ones (partial update).",
         R"({"type":"object","properties":{"id":{"type":"integer","minimum":1},"components":{"type":"object","description":"{\"<component>\": {<fields to change>}}"}},"required":["id","components"],"additionalProperties":false})",
         entity_set},
        {"entity.remove", CmdKind::Command, kEdit, "Removes components from an entity.",
         R"({"type":"object","properties":{"id":{"type":"integer","minimum":1},"components":{"type":"array","items":{"type":"string"}}},"required":["id","components"],"additionalProperties":false})",
         entity_remove},
        {"entity.destroy", CmdKind::Command, kEdit,
         "Destroys entities; ids that are not alive are counted, not errors.",
         R"({"type":"object","properties":{"ids":{"type":"array","items":{"type":"integer","minimum":1}}},"required":["ids"],"additionalProperties":false})",
         entity_destroy},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
