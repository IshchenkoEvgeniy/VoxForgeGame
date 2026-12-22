// Built-in commands of modifier stacks: model.modifier.* (phase 3 E3.1, ADR-046). The types and
// their parameters come from the table in model/modifiers.cpp.
#include "command/model_common.h"
#include "model/evaluate.h"
#include "model/modifiers.h"

#include <algorithm>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

using namespace modelcmd;
using model::Modifier;
using model::ModifierType;
using model::ParamDesc;
using model::ParamKind;
using model::ParamValue;

void write_number(JsonWriter& out, const ParamDesc& d, f64 v) {
    if (d.integral()) {
        out.i64(static_cast<i64>(v));
    } else {
        out.f64(v);
    }
}

void write_value(JsonWriter& out, const ParamDesc& d, const f64* v) {
    if (d.kind == ParamKind::Choice) {
        out.string(model::choice_name(d, static_cast<i32>(v[0])));
        return;
    }
    if (d.components() == 1) {
        write_number(out, d, v[0]);
        return;
    }
    out.begin_array();
    for (u32 c = 0; c < d.components(); ++c) {
        write_number(out, d, v[c]);
    }
    out.end_array();
}

const char* kind_name(ParamKind k) {
    switch (k) {
    case ParamKind::Int:
        return "integer";
    case ParamKind::Number:
        return "number";
    case ParamKind::Choice:
        return "choice";
    case ParamKind::IntVec:
        return "[integer, integer, integer]";
    case ParamKind::NumVec:
        return "[number, number, number]";
    case ParamKind::Part:
        return "part id or name";
    case ParamKind::Color:
        return "palette index, name or \"#rrggbb\"";
    }
    return "";
}

void write_modifier(JsonWriter& out, const Part& part, usize index) {
    const Modifier& m = part.modifiers[index];
    const model::ModifierInfo& info = model::modifier_info(m.type);
    out.begin_object();
    out.key("id");
    out.u64(m.id);
    out.key("index");
    out.u64(index);
    out.key("type");
    out.string(info.name);
    out.key("enabled");
    out.boolean(m.enabled);
    out.key("params");
    out.begin_object();
    for (usize i = 0; i < info.params.size(); ++i) {
        out.key(info.params[i].name);
        write_value(out, info.params[i], m.values[i].v);
    }
    out.end_object();
    if (const std::string* error = m.enabled ? model::modifier_error(part, m.id) : nullptr) {
        out.key("error");
        out.string(*error);
    }
    out.end_object();
}

void write_stack(JsonWriter& out, const Part& part) {
    out.key("part");
    out.string(part.name);
    out.key("source_voxels");
    out.u64(part.volume.count());
    out.key("shown_voxels");
    out.u64(part.shown().count());
    out.key("shown_bounds");
    write_box(out, part.shown().bounds());
}

bool value_from(Document& d, const Part& part, const ParamDesc& desc, yyjson_val* v, ParamValue* out,
                std::string* error) {
    ParamValue r;
    switch (desc.kind) {
    case ParamKind::Choice: {
        const i32 i = yyjson_is_str(v)
                          ? model::choice_index(desc, std::string_view(yyjson_get_str(v), yyjson_get_len(v)))
                          : -1;
        if (i < 0) {
            std::string list = desc.choices;
            std::replace(list.begin(), list.end(), '|', ' ');
            *error = std::format("'{}' must be one of: {}", desc.name, list);
            return false;
        }
        r.v[0] = i;
        break;
    }
    case ParamKind::Part: {
        const Part* o = part_from(d, v, error);
        if (!o) {
            return false;
        }
        if (!model::operand_allowed(d.model, part.id, o->id)) {
            *error = std::format("part '{}' cannot use '{}': it is the same part or depends on it", part.name,
                                 o->name);
            return false;
        }
        r.v[0] = o->id;
        break;
    }
    case ParamKind::Color: {
        u16 c = 0;
        if (!color_from(d, v, desc.name, &c, error)) {
            return false;
        }
        r.v[0] = c;
        break;
    }
    default: {
        const u32 n = desc.components();
        if (n > 1 && (!yyjson_is_arr(v) || yyjson_arr_size(v) != n)) {
            *error = std::format("'{}' must be {}", desc.name, kind_name(desc.kind));
            return false;
        }
        for (u32 c = 0; c < n; ++c) {
            yyjson_val* x = n > 1 ? yyjson_arr_get(v, c) : v;
            if (!yyjson_is_num(x)) {
                *error = std::format("'{}' must be {}", desc.name, kind_name(desc.kind));
                return false;
            }
            r.v[c] = yyjson_get_num(x);
        }
    }
    }
    if (!model::check_param(desc, r, error)) {
        return false;
    }
    *out = r;
    return true;
}

// Reads `params` into `m`; with `adding`, required ones must be there.
bool read_params(Document& d, const Part& part, yyjson_val* params, Modifier* m, bool adding,
                 std::string* error) {
    const model::ModifierInfo& info = model::modifier_info(m->type);
    if (params && !yyjson_is_obj(params)) {
        *error = "'params' must be an object (see model.modifier.types)";
        return false;
    }
    if (params) {
        usize i, n;
        yyjson_val *k, *v;
        yyjson_obj_foreach(params, i, n, k, v) {
            const std::string_view name(yyjson_get_str(k), yyjson_get_len(k));
            const auto it = std::find_if(info.params.begin(), info.params.end(),
                                         [&](const ParamDesc& x) { return name == x.name; });
            if (it == info.params.end()) {
                std::string list;
                for (const ParamDesc& x : info.params) {
                    list += list.empty() ? x.name : std::string(", ") + x.name;
                }
                *error = std::format("modifier '{}' has no parameter '{}' (parameters: {})", info.name, name,
                                     list);
                return false;
            }
            if (!value_from(d, part, *it, v, &m->values[static_cast<usize>(it - info.params.begin())],
                            error)) {
                return false;
            }
        }
    }
    for (const ParamDesc& x : info.params) {
        if (adding && x.required && (!params || !yyjson_obj_get(params, x.name))) {
            *error = std::format("modifier '{}' needs params.{}: {}", info.name, x.name, x.doc);
            return false;
        }
    }
    return true;
}

// The modifier named by 'modifier' (its id). Returns its index, or -1 with an error.
i64 find_modifier(const Part& part, yyjson_val* p, std::string* error) {
    yyjson_val* v = params::get(p, "modifier");
    if (!v || !yyjson_is_uint(v)) {
        *error = "'modifier' must be a modifier id (see model.modifier.list)";
        return -1;
    }
    for (usize i = 0; i < part.modifiers.size(); ++i) {
        if (part.modifiers[i].id == yyjson_get_uint(v)) {
            return static_cast<i64>(i);
        }
    }
    *error =
        std::format("part '{}' has no modifier {} (see model.modifier.list)", part.name, yyjson_get_uint(v));
    return -1;
}

bool get_index(yyjson_val* p, usize count, usize* out, std::string* error) {
    if (params::get(p, "index")) {
        u64 i = 0;
        if (!params::get_u64(p, "index", 0, 0, count, &i, error)) {
            return false;
        }
        *out = static_cast<usize>(i);
    }
    return true;
}

// Computes the new stack at once; if the changed modifier cannot be applied, puts the old stack back.
bool accept(VfEngine& e, Document& d, Part& part, u32 id, std::vector<Modifier>&& before,
            std::string* error) {
    refresh(e, d);
    if (const std::string* why = model::modifier_error(part, id)) {
        *error = std::format("modifier not changed: {}", *why);
        part.modifiers = std::move(before);
        return false;
    }
    d.dirty = true;
    return true;
}

VfResult modifier_types(VfEngine&, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    out.begin_object();
    out.key("types");
    out.begin_array();
    for (u8 t = 0; t < static_cast<u8>(ModifierType::Count); ++t) {
        const model::ModifierInfo& info = model::modifier_info(static_cast<ModifierType>(t));
        out.begin_object();
        out.key("type");
        out.string(info.name);
        out.key("doc");
        out.string(info.doc);
        out.key("params");
        out.begin_array();
        for (const ParamDesc& d : info.params) {
            out.begin_object();
            out.key("name");
            out.string(d.name);
            out.key("kind");
            out.string(kind_name(d.kind));
            out.key("doc");
            out.string(d.doc);
            if (d.required) {
                out.key("required");
                out.boolean(true);
            } else {
                out.key("default");
                write_value(out, d, d.def);
            }
            if (d.kind == ParamKind::Choice) {
                out.key("choices");
                out.begin_array();
                for (i32 i = 0; i <= static_cast<i32>(d.hi); ++i) {
                    out.string(model::choice_name(d, i));
                }
                out.end_array();
            } else if (d.kind != ParamKind::Part && d.kind != ParamKind::Color) {
                out.key("min");
                write_number(out, d, d.lo);
                out.key("max");
                write_number(out, d, d.hi);
            }
            out.end_object();
        }
        out.end_array();
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult modifier_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    yyjson_val* pv = params::get(p, "part");
    const Part* part = pv ? part_from(*d, pv, error) : d->model.find_part(d->active_part);
    if (!part) {
        if (!pv) {
            *error = "the model has no active part";
        }
        return VF_ERR_NOT_FOUND;
    }
    refresh(e, *d);
    out.begin_object();
    write_stack(out, *part);
    out.key("modifiers");
    out.begin_array();
    for (usize i = 0; i < part->modifiers.size(); ++i) {
        write_modifier(out, *part, i);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

void write_changed(JsonWriter& out, const Part& part, usize index) {
    out.begin_object();
    out.key("modifier");
    out.u64(part.modifiers[index].id);
    write_stack(out, part);
    out.key("state");
    write_modifier(out, part, index);
    out.end_object();
}

VfResult modifier_add(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "type", "params", "index", "enabled"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_edit_part(*d, p, error);
    if (!part)
        return VF_ERR_INVALID_ARG;
    std::string_view type_name;
    bool enabled = true;
    if (!params::get_str(p, "type", &type_name, error, true) ||
        !params::get_bool(p, "enabled", true, &enabled, error))
        return VF_ERR_INVALID_ARG;
    ModifierType type;
    if (!model::parse_modifier_type(type_name, &type)) {
        std::string list;
        for (u8 t = 0; t < static_cast<u8>(ModifierType::Count); ++t) {
            list += (list.empty() ? "" : ", ") +
                    std::string(model::modifier_info(static_cast<ModifierType>(t)).name);
        }
        *error = std::format("unknown modifier type '{}' (types: {})", type_name, list);
        return VF_ERR_INVALID_ARG;
    }
    if (part->modifiers.size() >= model::kMaxModifiers) {
        *error =
            std::format("a part can have at most {} modifiers: apply some of them", model::kMaxModifiers);
        return VF_ERR_INVALID_ARG;
    }
    usize index = part->modifiers.size();
    Modifier m = model::make_modifier(type);
    if (!get_index(p, part->modifiers.size(), &index, error) ||
        !read_params(*d, *part, params::get(p, "params"), &m, true, error))
        return VF_ERR_INVALID_ARG;
    m.enabled = enabled;
    m.id = part->next_modifier_id;
    std::vector<Modifier> before = part->modifiers;
    part->modifiers.insert(part->modifiers.begin() + static_cast<std::ptrdiff_t>(index), m);
    if (!accept(e, *d, *part, m.id, std::move(before), error))
        return VF_ERR_INVALID_ARG;
    ++part->next_modifier_id;
    write_changed(out, *part, index);
    return VF_OK;
}

VfResult modifier_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "modifier", "params", "index", "enabled"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_edit_part(*d, p, error);
    const i64 at = part ? find_modifier(*part, p, error) : -1;
    if (at < 0)
        return VF_ERR_INVALID_ARG;
    usize index = static_cast<usize>(at);
    Modifier m = part->modifiers[index];
    if (!read_params(*d, *part, params::get(p, "params"), &m, false, error) ||
        !params::get_bool(p, "enabled", m.enabled, &m.enabled, error) ||
        !get_index(p, part->modifiers.size() - 1, &index, error))
        return VF_ERR_INVALID_ARG;
    std::vector<Modifier> before = part->modifiers;
    part->modifiers.erase(part->modifiers.begin() + static_cast<std::ptrdiff_t>(at));
    part->modifiers.insert(part->modifiers.begin() + static_cast<std::ptrdiff_t>(index), m);
    if (!accept(e, *d, *part, m.id, std::move(before), error))
        return VF_ERR_INVALID_ARG;
    write_changed(out, *part, index);
    return VF_OK;
}

VfResult modifier_remove(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "modifier"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_edit_part(*d, p, error);
    const i64 at = part ? find_modifier(*part, p, error) : -1;
    if (at < 0)
        return VF_ERR_INVALID_ARG;
    part->modifiers.erase(part->modifiers.begin() + at);
    d->dirty = true;
    refresh(e, *d);
    out.begin_object();
    out.key("removed");
    out.u64(yyjson_get_uint(params::get(p, "modifier")));
    out.key("left");
    out.u64(part->modifiers.size());
    write_stack(out, *part);
    out.end_object();
    return VF_OK;
}

VfResult modifier_apply(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "modifier"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_edit_part(*d, p, error);
    if (!part)
        return VF_ERR_INVALID_ARG;
    usize count = part->modifiers.size();
    if (params::get(p, "modifier")) {
        const i64 at = find_modifier(*part, p, error);
        if (at < 0)
            return VF_ERR_INVALID_ARG;
        if (!part->modifiers[static_cast<usize>(at)].enabled) {
            *error = "this modifier is disabled: enable it first (or remove it)";
            return VF_ERR_INVALID_ARG;
        }
        count = static_cast<usize>(at) + 1;
    }
    const bool any =
        std::any_of(part->modifiers.begin(), part->modifiers.begin() + static_cast<std::ptrdiff_t>(count),
                    [](const Modifier& m) { return m.enabled; });
    if (!any) {
        *error = std::format("part '{}' has no enabled modifiers to apply", part->name);
        return VF_ERR_INVALID_ARG;
    }
    refresh(e, *d); // booleans take the other part's result
    voxel::Volume result;
    std::vector<std::pair<u32, std::string>> errors;
    model::evaluate_stack(d->model, *part, count, &e.jobs, &result, &errors);
    if (!errors.empty()) {
        *error =
            std::format("modifier {} cannot be applied: {}", errors.front().first, errors.front().second);
        return VF_ERR_INVALID_ARG;
    }
    for (const IVec3 b : part->volume.sorted_bricks()) {
        if (!result.find_brick(b)) {
            part->volume.put_brick(b, voxel::Brick{});
        }
    }
    for (const IVec3 b : result.sorted_bricks()) {
        part->volume.put_brick(b, *result.find_brick(b));
    }
    std::vector<Modifier> left;
    for (usize i = 0; i < part->modifiers.size(); ++i) {
        if (i >= count || !part->modifiers[i].enabled) {
            left.push_back(part->modifiers[i]);
        }
    }
    const usize applied = part->modifiers.size() - left.size();
    part->modifiers = std::move(left);
    if (d->selection.part == part->id) {
        d->selection.clear(); // the selected positions no longer mean the same voxels
    }
    d->dirty = true;
    refresh(e, *d);
    out.begin_object();
    out.key("applied");
    out.u64(applied);
    out.key("left");
    out.u64(part->modifiers.size());
    write_stack(out, *part);
    out.end_object();
    return VF_OK;
}

#define VF_M_MODIFIER "\"modifier\":{\"type\":\"integer\",\"minimum\":1,\"description\":\"modifier id\"}"
#define VF_M_PARAMS                                                                                          \
    "\"params\":{\"type\":\"object\",\"description\":\"parameters of the type: see model.modifier.types\"}"
#define VF_M_ENABLED "\"enabled\":{\"type\":\"boolean\"}"
#define VF_M_INDEX                                                                                           \
    "\"index\":{\"type\":\"integer\",\"minimum\":0,\"description\":\"place in the stack, 0 is applied "      \
    "first\"}"

} // namespace

void register_modifier_commands(VfEngine& e) {
    constexpr u32 kEdit = VF_CMD_FLAG_AI_EXPOSED;
    const NativeCommandDesc list[] = {
        {"model.modifier.types", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Types of modifiers with their parameters, defaults and limits.",
         "{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}", modifier_types},
        {"model.modifier.list", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Modifier stack of a part in the order of application, with the size of the source and of the "
         "result. `error`: why a modifier is skipped now.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT
         "},\"additionalProperties\":false}",
         modifier_list},
        {"model.modifier.add", CmdKind::Command, kEdit,
         "Adds a modifier to a part: mirror, array, radial, boolean, hollow, thicken, smooth, noise, twist, "
         "bend, taper, recolor. The source voxels stay as they are: editing commands change them, views, "
         "stats and export show the result.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT
         ",\"type\":{\"type\":\"string\",\"enum\":[\"mirror\",\"array\",\"radial\",\"boolean\",\"hollow\","
         "\"thicken\",\"smooth\",\"noise\",\"twist\",\"bend\",\"taper\",\"recolor\"]}," VF_M_PARAMS
         "," VF_M_INDEX "," VF_M_ENABLED "},\"required\":[\"type\"],\"additionalProperties\":false}",
         recorded<modifier_add>},
        {"model.modifier.set", CmdKind::Command, kEdit,
         "Changes a modifier: the given parameters, enabled, place in the stack.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT "," VF_M_MODIFIER
         "," VF_M_PARAMS "," VF_M_INDEX "," VF_M_ENABLED
         "},\"required\":[\"modifier\"],\"additionalProperties\":false}",
         recorded<modifier_set>},
        {"model.modifier.remove", CmdKind::Command, kEdit, "Removes a modifier; the source voxels stay.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT "," VF_M_MODIFIER
         "},\"required\":[\"modifier\"],\"additionalProperties\":false}",
         recorded<modifier_remove>},
        {"model.modifier.apply", CmdKind::Command, kEdit,
         "Bakes modifiers into the source voxels and removes them: the whole stack, or everything up to and "
         "including `modifier`. Disabled modifiers stay in the stack.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT "," VF_M_MODIFIER
         "},\"additionalProperties\":false}",
         recorded<modifier_apply>},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
