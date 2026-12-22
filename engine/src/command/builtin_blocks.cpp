// Block families and the test stand: shape.*, family.*, bench.* (phase 3 E6a, ADR-051).
// docs/architecture/11-voxel-editor.md, "Семейства блоков и тестовый стенд".
#include "app/engine.h"
#include "app/stand.h"
#include "command/commands.h"
#include "command/model_common.h"
#include "command/params.h"
#include "platform/platform.h"
#include "world/voxel_content.h"

#include <algorithm>
#include <format>
#include <map>
#include <yyjson.h>

namespace vf {
namespace {

using namespace blocks;
using modelcmd::write_vec3;
using params::check_keys;

constexpr usize kMaxCells = 65536;
constexpr usize kMaxFile = 16u << 20;

std::string_view str_of(yyjson_val* v) {
    return v && yyjson_is_str(v) ? std::string_view(yyjson_get_str(v), yyjson_get_len(v))
                                 : std::string_view();
}

void write_strings(JsonWriter& out, const std::vector<std::string>& v) {
    out.begin_array();
    for (const std::string& s : v) {
        out.string(s);
    }
    out.end_array();
}

void write_props(JsonWriter& out, std::span<const Property> props) {
    out.begin_object();
    for (const Property& p : props) {
        out.key(p.name);
        write_strings(out, p.values);
    }
    out.end_object();
}

void write_params(JsonWriter& out, const std::vector<Param>& params) {
    out.begin_object();
    for (const Param& p : params) {
        out.key(p.name);
        out.i64(p.value);
    }
    out.end_object();
}

// ---- parameters ----

bool params_from(yyjson_val* v, std::vector<Param>* out, std::string* error) {
    if (!yyjson_is_obj(v)) {
        *error = "'params' must be an object of integers";
        return false;
    }
    usize i, n;
    yyjson_val *key, *val;
    yyjson_obj_foreach(v, i, n, key, val) {
        i32 x = 0;
        const std::string name(str_of(key));
        if (yyjson_is_null(val)) { // back to the default
            std::erase_if(*out, [&](const Param& p) { return p.name == name; });
            continue;
        }
        if (!modelcmd::parse_i32(val, -1024, 1024, &x)) {
            *error = std::format("params.{} must be an integer -1024..1024 (or null: the default)", name);
            return false;
        }
        const auto it =
            std::find_if(out->begin(), out->end(), [&](const Param& p) { return p.name == name; });
        if (it == out->end()) {
            out->push_back({name, x});
        } else {
            it->value = x;
        }
    }
    return true;
}

bool strings_from(yyjson_val* v, std::string_view what, std::vector<std::string>* out, std::string* error) {
    out->clear();
    if (!yyjson_is_arr(v)) {
        *error = std::format("'{}' must be an array of strings", what);
        return false;
    }
    usize i, n;
    yyjson_val* e;
    yyjson_arr_foreach(v, i, n, e) {
        if (!yyjson_is_str(e)) {
            *error = std::format("'{}' must be an array of strings", what);
            return false;
        }
        out->emplace_back(str_of(e));
    }
    return true;
}

bool value_from(yyjson_val* v, std::string* out) {
    if (yyjson_is_bool(v)) {
        *out = yyjson_get_bool(v) ? "true" : "false";
    } else if (yyjson_is_uint(v)) {
        *out = std::to_string(yyjson_get_uint(v));
    } else if (yyjson_is_str(v)) {
        *out = str_of(v);
    } else {
        return false;
    }
    return true;
}

bool rules_from(yyjson_val* v, std::vector<Rule>* out, std::string* error) {
    out->clear();
    if (!yyjson_is_arr(v)) {
        *error = "'rules' must be an array of { type, ... }";
        return false;
    }
    usize i, n;
    yyjson_val* e;
    yyjson_arr_foreach(v, i, n, e) {
        if (!yyjson_is_obj(e) ||
            !check_keys(e, {"type", "tags", "full_face", "property", "facing", "half", "axis"}, error)) {
            return false;
        }
        Rule r;
        const std::string_view type = str_of(yyjson_obj_get(e, "type"));
        bool known = false;
        for (u32 k = 0; k <= static_cast<u32>(Rule::Kind::Orient); ++k) {
            if (type == rule_name(static_cast<Rule::Kind>(k))) {
                r.kind = static_cast<Rule::Kind>(k);
                known = true;
            }
        }
        if (!known) {
            *error =
                std::format("unknown rule '{}' (connect_sides, stair_corner, in_line, pair, orient)", type);
            return false;
        }
        yyjson_val* tags = yyjson_obj_get(e, "tags");
        std::string_view property, facing, half, axis;
        if ((tags && !strings_from(tags, "tags", &r.tags, error)) ||
            !params::get_bool(e, "full_face", false, &r.full_face, error) ||
            !params::get_str(e, "property", &property, error, false) ||
            !params::get_str(e, "facing", &facing, error, false) ||
            !params::get_str(e, "half", &half, error, false) ||
            !params::get_str(e, "axis", &axis, error, false)) {
            return false;
        }
        if ((!facing.empty() && facing != "look" && facing != "look_opposite" && facing != "face") ||
            (!half.empty() && half != "hit") || (!axis.empty() && axis != "face")) {
            *error = "orient: facing is look, look_opposite or face; half is \"hit\"; axis is \"face\"";
            return false;
        }
        r.property = property;
        r.facing = facing;
        r.half = half;
        r.axis = axis;
        out->push_back(std::move(r));
    }
    return true;
}

// `family`, or the only open one.
LoadedFamily* get_family(VfEngine& e, yyjson_val* p, std::string* error) {
    std::string_view name;
    if (!params::get_str(p, "family", &name, error, false)) {
        return nullptr;
    }
    const Library& lib = e.blocks.library;
    if (name.empty()) {
        if (lib.families().size() == 1) {
            return lib.families()[0].get();
        }
        *error = lib.families().empty()
                     ? "no open family: call family.new or family.open first"
                     : "several families are open: name one with 'family' (see family.list)";
        return nullptr;
    }
    LoadedFamily* f = lib.find_family(name);
    if (!f) {
        *error = std::format("no open family '{}' (see family.list)", name);
    }
    return f;
}

bool get_stand(VfEngine& e, std::string* error) {
    if (!e.blocks.open) {
        *error = "no stand: call bench.new, bench.open or bench.layout first";
    }
    return e.blocks.open;
}

bool pos_from(yyjson_val* v, IVec3* out, std::string* error) {
    if (!modelcmd::vec3_from(v, out) || yyjson_arr_size(v) != 3) {
        *error = "'pos' must be [x, y, z] in blocks";
        return false;
    }
    return true;
}

// ---- shapes ----

VfResult shape_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view name;
    if (!check_keys(p, {"shape"}, error) || !params::get_str(p, "shape", &name, error, false))
        return VF_ERR_INVALID_ARG;
    if (!name.empty() && !e.blocks.library.find_shape(name)) {
        *error = std::format("unknown shape '{}' (see shape.list)", name);
        return VF_ERR_NOT_FOUND;
    }
    out.begin_object();
    out.key("shapes");
    out.begin_array();
    for (const Shape& s : e.blocks.library.shapes()) {
        if (!name.empty() && s.name != name) {
            continue;
        }
        out.begin_object();
        out.key("name");
        out.string(s.name);
        out.key("description");
        out.string(s.description);
        out.key("states");
        out.u64(state_count(s.properties));
        out.key("properties");
        write_props(out, s.properties);
        out.key("params");
        write_params(out, s.params);
        out.key("tags");
        write_strings(out, s.tags);
        out.key("source");
        out.string(s.path.empty() ? std::string_view("engine") : std::string_view(s.path));
        if (!name.empty()) {
            out.key("rules");
            out.raw(rules_json(s.rules));
            out.key("elements");
            out.u64(s.elements.size());
            std::vector<std::string> slots;
            for (const Element& el : s.elements) {
                if (std::find(slots.begin(), slots.end(), el.slot) == slots.end()) {
                    slots.push_back(el.slot);
                }
            }
            out.key("slots");
            write_strings(out, slots);
        }
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult shape_load(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view path;
    if (!check_keys(p, {"path"}, error) || !params::get_str(p, "path", &path, error, true))
        return VF_ERR_INVALID_ARG;
    Shape s;
    if (!load_shape(platform::path_absolute(path), &s, error))
        return VF_ERR_VALIDATION;
    const std::string name = s.name;
    const u32 states = state_count(s.properties);
    const usize elements = s.elements.size();
    if (!e.blocks.library.add_shape(std::move(s), error))
        return VF_ERR_VALIDATION;
    sync_stand(e, false);
    out.begin_object();
    out.key("shape");
    out.string(name);
    out.key("states");
    out.u64(states);
    out.key("elements");
    out.u64(elements);
    out.end_object();
    return VF_OK;
}

// One state of a shape as an ordinary model: a part per element, slots as palette names. Also how
// a drawn template (`model = ...`) begins.
VfResult shape_preview(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view name, state_param;
    if (!check_keys(p, {"shape", "params", "state"}, error) ||
        !params::get_str(p, "shape", &name, error, true) ||
        !params::get_str(p, "state", &state_param, error, false))
        return VF_ERR_INVALID_ARG;
    const Shape* s = e.blocks.library.find_shape(name);
    if (!s) {
        *error = std::format("unknown shape '{}' (see shape.list)", name);
        return VF_ERR_NOT_FOUND;
    }
    std::vector<Param> values = s->params;
    if (yyjson_val* v = params::get(p, "params")) {
        const usize known = values.size();
        if (!params_from(v, &values, error))
            return VF_ERR_INVALID_ARG;
        if (values.size() != known) {
            *error = std::format("shape '{}' has no parameter '{}'", name, values.back().name);
            return VF_ERR_INVALID_ARG;
        }
    }
    BlockType names; // only to parse the state
    names.name = s->name;
    names.shape.properties = s->properties;
    u32 state = 0;
    if (!names.parse_state(state_param, &state, error))
        return VF_ERR_INVALID_ARG;
    std::vector<Box> boxes;
    Orientation turn;
    if (!state_boxes(*s, values, state, &boxes, &turn, error))
        return VF_ERR_VALIDATION;
    model::Model m = model::Model::make_default(name);
    m.palette.resize(1);
    m.parts.clear();
    std::map<std::string, u16> slots;
    for (const Box& b : boxes) {
        const Element& el = s->elements[b.element];
        auto [it, added] = slots.try_emplace(el.slot, static_cast<u16>(m.palette.size()));
        if (added) {
            constexpr u8 kTints[4][3] = {{176, 134, 86}, {90, 92, 100}, {120, 160, 200}, {190, 110, 110}};
            const u8* c = kTints[(m.palette.size() - 1) % 4];
            model::PaletteEntry entry;
            entry.r = c[0];
            entry.g = c[1];
            entry.b = c[2];
            entry.name = el.slot;
            m.palette.push_back(entry);
        }
        model::Part* part = m.find_part(std::string_view(el.name));
        if (!part) {
            model::Part fresh;
            fresh.id = m.next_part_id++;
            fresh.name = el.name;
            m.parts.push_back(std::move(fresh));
            part = &m.parts.back();
        }
        part->volume.fill_box({b.from, b.to - IVec3{1, 1, 1}}, it->second);
    }
    model::Document& d = e.models.create(std::move(m));
    out.begin_object();
    out.key("model");
    out.u64(d.id);
    out.key("state");
    out.string(state_text(s->properties, state));
    out.key("parts");
    out.u64(d.model.parts.size());
    out.key("voxels");
    out.u64(d.model.voxel_count());
    out.end_object();
    return VF_OK;
}

// ---- families ----

void write_block(JsonWriter& out, const LoadedFamily& f, const BlockType& t, bool full) {
    out.begin_object();
    out.key("name");
    out.string(t.name);
    out.key("shape");
    out.string(t.shape.name);
    out.key("states");
    out.u64(t.count());
    if (full) {
        out.key("properties");
        write_props(out, t.props());
        out.key("default");
        out.string(state_text(t.props(), default_state(t.props())));
        out.key("params");
        write_params(out, t.shape.params);
        out.key("tags");
        write_strings(out, t.shape.tags);
        out.key("rules");
        out.raw(rules_json(t.shape.rules));
        out.key("baked_elements");
        out.u64(bake_elements(t).size());
    }
    (void)f;
    out.end_object();
}

void write_family(JsonWriter& out, const LoadedFamily& f, bool full) {
    out.begin_object();
    out.key("family");
    out.string(f.source.name);
    out.key("path");
    out.string(f.source.path);
    out.key("unsaved_changes");
    out.boolean(f.dirty);
    u64 states = 0;
    for (const auto& t : f.blocks.types) {
        states += t->count();
    }
    out.key("states");
    out.u64(states);
    out.key("colors");
    out.u64(f.blocks.palette.size() - 1);
    if (full) {
        out.key("params");
        write_params(out, f.source.params);
        out.key("material");
        out.begin_object();
        for (const SlotMaterial& m : f.source.material) {
            out.key(m.slot);
            out.begin_object();
            if (!m.model.empty()) {
                out.key("model");
                out.string(m.model);
            } else {
                out.key("pattern");
                out.string(m.pattern);
                out.key("color");
                out.string(m.color);
                if (!m.color2.empty()) {
                    out.key("color2");
                    out.string(m.color2);
                }
            }
            out.end_object();
        }
        out.end_object();
    }
    out.key("blocks");
    out.begin_array();
    for (const auto& t : f.blocks.types) {
        write_block(out, f, *t, full);
    }
    out.end_array();
    out.key("warnings");
    write_strings(out, f.blocks.warnings);
    out.end_object();
}

bool material_from(yyjson_val* v, std::vector<SlotMaterial>* out, std::string* error) {
    if (!yyjson_is_obj(v)) {
        *error = "'material' must be { slot: { pattern, color, color2 } or { model } }";
        return false;
    }
    usize i, n;
    yyjson_val *key, *val;
    yyjson_obj_foreach(v, i, n, key, val) {
        const std::string slot(str_of(key));
        if (yyjson_is_null(val)) {
            std::erase_if(*out, [&](const SlotMaterial& m) { return m.slot == slot; });
            continue;
        }
        std::string_view pattern, color, color2, model;
        if (!yyjson_is_obj(val) || !check_keys(val, {"pattern", "color", "color2", "model"}, error) ||
            !params::get_str(val, "pattern", &pattern, error, false) ||
            !params::get_str(val, "color", &color, error, false) ||
            !params::get_str(val, "color2", &color2, error, false) ||
            !params::get_str(val, "model", &model, error, false)) {
            if (error->empty()) {
                *error = std::format("material.{} must be an object", slot);
            }
            return false;
        }
        if (!pattern.empty() && !is_pattern(pattern)) {
            *error = std::format("unknown pattern '{}' (solid, planks, log, stone, bricks)", pattern);
            return false;
        }
        auto it =
            std::find_if(out->begin(), out->end(), [&](const SlotMaterial& m) { return m.slot == slot; });
        if (it == out->end()) {
            out->push_back({});
            it = out->end() - 1;
            it->slot = slot;
        }
        const auto take = [&](const char* k, std::string_view from, std::string* to) {
            if (params::get(val, k)) {
                *to = from;
            }
        };
        take("pattern", pattern, &it->pattern);
        take("color", color, &it->color);
        take("color2", color2, &it->color2);
        take("model", model, &it->model);
        if (!params::get(val, "model") && (params::get(val, "pattern") || params::get(val, "color"))) {
            it->model.clear();
        }
    }
    return true;
}

// Puts a changed family in place as one undo step.
VfResult change_family(VfEngine& e, const LoadedFamily& now, Family next, JsonWriter& out,
                       std::string* error) {
    Family before = now.source;
    const std::string name = next.name;
    if (!e.blocks.library.put_family(std::move(next), true, error))
        return VF_ERR_VALIDATION;
    push_block_edit(e.blocks, std::move(before));
    sync_stand(e, false);
    write_family(out, *e.blocks.library.find_family(name), false);
    return VF_OK;
}

VfResult family_new(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view name, pattern = "planks", color, color2;
    if (!check_keys(p, {"name", "pattern", "color", "color2", "material", "params", "shapes"}, error) ||
        !params::get_str(p, "name", &name, error, true) ||
        !params::get_str(p, "pattern", &pattern, error, false) ||
        !params::get_str(p, "color", &color, error, false) ||
        !params::get_str(p, "color2", &color2, error, false))
        return VF_ERR_INVALID_ARG;
    if (!valid_family_name(name)) {
        *error = "'name' must be written with a-z, 0-9 and _";
        return VF_ERR_INVALID_ARG;
    }
    if (e.blocks.library.find_family(name)) {
        *error = std::format("family '{}' is already open: change it with family.set and family.put", name);
        return VF_ERR_ALREADY_EXISTS;
    }
    if (!is_pattern(pattern)) {
        *error = std::format("unknown pattern '{}' (solid, planks, log, stone, bricks)", pattern);
        return VF_ERR_INVALID_ARG;
    }
    Family f;
    f.name = name;
    SlotMaterial main;
    main.pattern = pattern;
    main.color = color.empty() ? "#b08650" : std::string(color);
    main.color2 = color2;
    f.material.push_back(main);
    SlotMaterial accent; // handles and other metal parts
    accent.slot = "accent";
    accent.color = "#5a5c64";
    f.material.push_back(accent);
    std::vector<std::string> shapes{"block", "slab", "stairs", "fence", "gate", "wall", "tile"};
    if (yyjson_val* v = params::get(p, "shapes"); v && !strings_from(v, "shapes", &shapes, error))
        return VF_ERR_INVALID_ARG;
    if (yyjson_val* v = params::get(p, "params"); v && !params_from(v, &f.params, error))
        return VF_ERR_INVALID_ARG;
    if (yyjson_val* v = params::get(p, "material"); v && !material_from(v, &f.material, error))
        return VF_ERR_INVALID_ARG;
    for (const std::string& s : shapes) {
        Member m;
        m.shape = s;
        f.members.push_back(std::move(m));
    }
    if (!e.blocks.library.put_family(std::move(f), true, error))
        return VF_ERR_VALIDATION;
    sync_stand(e, false);
    write_family(out, *e.blocks.library.find_family(name), false);
    return VF_OK;
}

VfResult family_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    out.begin_object();
    out.key("families");
    out.begin_array();
    for (const auto& f : e.blocks.library.families()) {
        write_family(out, *f, false);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult family_info(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"family"}, error))
        return VF_ERR_INVALID_ARG;
    const LoadedFamily* f = get_family(e, p, error);
    if (!f)
        return VF_ERR_NOT_FOUND;
    write_family(out, *f, true);
    return VF_OK;
}

bool open_family(VfEngine& e, const std::string& path, std::string* name, std::string* error) {
    std::string text;
    if (!platform::file_read_all(path, &text, kMaxFile, error)) {
        *error = std::format("{}: {}", path, *error);
        return false;
    }
    Family f;
    if (!parse_family(text, path, &f, error)) {
        return false;
    }
    *name = f.name;
    if (const LoadedFamily* now = e.blocks.library.find_family(f.name); now && now->dirty) {
        *error = std::format("family '{}' is open and has unsaved changes: save or close it first", f.name);
        return false;
    }
    if (!e.blocks.library.put_family(std::move(f), false, error)) {
        *error = std::format("{}: {}", path, *error);
        return false;
    }
    return true;
}

VfResult family_open(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view path;
    if (!check_keys(p, {"path"}, error) || !params::get_str(p, "path", &path, error, true))
        return VF_ERR_INVALID_ARG;
    std::string name;
    if (!open_family(e, platform::path_absolute(path), &name, error))
        return VF_ERR_VALIDATION;
    sync_stand(e, false);
    write_family(out, *e.blocks.library.find_family(name), false);
    return VF_OK;
}

VfResult family_save(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view path_param;
    if (!check_keys(p, {"family", "path"}, error) || !params::get_str(p, "path", &path_param, error, false))
        return VF_ERR_INVALID_ARG;
    LoadedFamily* f = get_family(e, p, error);
    if (!f)
        return VF_ERR_NOT_FOUND;
    const std::string path = path_param.empty() ? f->source.path : platform::path_absolute(path_param);
    if (!path.ends_with(kFamilyExt)) {
        *error = path.empty() ? "the family has no file yet: give 'path'"
                              : std::format("a family is saved as *{}", kFamilyExt);
        return VF_ERR_INVALID_ARG;
    }
    const std::string text = family_to_toml(f->source);
    if (!platform::file_write_atomic(path, text, error))
        return VF_ERR_UNKNOWN;
    f->source.path = path;
    f->dirty = false;
    out.begin_object();
    out.key("path");
    out.string(path);
    out.key("bytes");
    out.u64(text.size());
    out.end_object();
    return VF_OK;
}

VfResult family_close(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"family"}, error))
        return VF_ERR_INVALID_ARG;
    const LoadedFamily* f = get_family(e, p, error);
    if (!f)
        return VF_ERR_NOT_FOUND;
    const std::string name = f->source.name;
    const bool dirty = f->dirty;
    e.blocks.library.remove_family(name);
    const auto stale = [&](const BlocksRuntime::Edit& x) { return x.family && x.family->name == name; };
    std::erase_if(e.blocks.undo, stale);
    std::erase_if(e.blocks.redo, stale);
    sync_stand(e, false);
    out.begin_object();
    out.key("closed");
    out.string(name);
    out.key("unsaved_changes");
    out.boolean(dirty);
    out.end_object();
    return VF_OK;
}

VfResult family_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"family", "params", "material"}, error))
        return VF_ERR_INVALID_ARG;
    const LoadedFamily* now = get_family(e, p, error);
    if (!now)
        return VF_ERR_NOT_FOUND;
    Family f = now->source;
    if (yyjson_val* v = params::get(p, "params"); v && !params_from(v, &f.params, error))
        return VF_ERR_INVALID_ARG;
    if (yyjson_val* v = params::get(p, "material"); v && !material_from(v, &f.material, error))
        return VF_ERR_INVALID_ARG;
    return change_family(e, *now, std::move(f), out, error);
}

VfResult family_put(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view block, shape, name;
    if (!check_keys(p, {"family", "block", "shape", "name", "params", "values", "tags", "rules"}, error) ||
        !params::get_str(p, "block", &block, error, false) ||
        !params::get_str(p, "shape", &shape, error, false) ||
        !params::get_str(p, "name", &name, error, false))
        return VF_ERR_INVALID_ARG;
    const LoadedFamily* now = get_family(e, p, error);
    if (!now)
        return VF_ERR_NOT_FOUND;
    Family f = now->source;
    Member* m = nullptr;
    if (!block.empty()) {
        for (Member& x : f.members) {
            if (member_name(f, x) == block) {
                m = &x;
            }
        }
        if (!m) {
            *error = std::format("family '{}' has no block '{}'", f.name, block);
            return VF_ERR_NOT_FOUND;
        }
    } else if (shape.empty()) {
        *error = "give 'shape' to add a block, or 'block' to change one";
        return VF_ERR_INVALID_ARG;
    } else {
        f.members.emplace_back();
        m = &f.members.back();
    }
    if (!shape.empty()) {
        m->shape = shape;
    }
    if (!name.empty()) {
        if (!valid_family_name(name)) {
            *error = "'name' must be written with a-z, 0-9 and _";
            return VF_ERR_INVALID_ARG;
        }
        m->name = name;
    }
    if (yyjson_val* v = params::get(p, "params"); v && !params_from(v, &m->params, error))
        return VF_ERR_INVALID_ARG;
    if (yyjson_val* v = params::get(p, "values")) {
        if (!yyjson_is_obj(v)) {
            *error = "'values' must be { property: [values] }";
            return VF_ERR_INVALID_ARG;
        }
        m->values.clear();
        usize i, n;
        yyjson_val *key, *val;
        yyjson_obj_foreach(v, i, n, key, val) {
            Property prop;
            prop.name = str_of(key);
            usize j, k;
            yyjson_val* x;
            yyjson_arr_foreach(val, j, k, x) {
                prop.values.emplace_back();
                if (!value_from(x, &prop.values.back())) {
                    *error = "'values' must be { property: [values] }";
                    return VF_ERR_INVALID_ARG;
                }
            }
            m->values.push_back(std::move(prop));
        }
    }
    if (yyjson_val* v = params::get(p, "tags")) {
        m->own_tags = !yyjson_is_null(v);
        m->tags.clear();
        if (m->own_tags && !strings_from(v, "tags", &m->tags, error))
            return VF_ERR_INVALID_ARG;
    }
    if (yyjson_val* v = params::get(p, "rules")) {
        m->own_rules = !yyjson_is_null(v);
        m->rules.clear();
        if (m->own_rules && !rules_from(v, &m->rules, error))
            return VF_ERR_INVALID_ARG;
    }
    return change_family(e, *now, std::move(f), out, error);
}

VfResult family_remove(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view block;
    if (!check_keys(p, {"family", "block"}, error) || !params::get_str(p, "block", &block, error, true))
        return VF_ERR_INVALID_ARG;
    const LoadedFamily* now = get_family(e, p, error);
    if (!now)
        return VF_ERR_NOT_FOUND;
    Family f = now->source;
    if (std::erase_if(f.members, [&](const Member& m) { return member_name(now->source, m) == block; }) ==
        0) {
        *error = std::format("family '{}' has no block '{}'", f.name, block);
        return VF_ERR_NOT_FOUND;
    }
    return change_family(e, *now, std::move(f), out, error);
}

VfResult family_bake(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view pack_param;
    if (!check_keys(p, {"family", "pack"}, error) || !params::get_str(p, "pack", &pack_param, error, true))
        return VF_ERR_INVALID_ARG;
    const LoadedFamily* f = get_family(e, p, error);
    if (!f)
        return VF_ERR_NOT_FOUND;
    const std::string pack = platform::path_absolute(pack_param);
    if (!platform::file_exists(pack + "/pack.toml")) {
        *error = std::format("{} is not a content pack: it has no pack.toml", pack);
        return VF_ERR_NOT_FOUND;
    }
    const std::vector<BakedFile> files = bake_family(f->source, f->blocks);
    // The types must load as chapter 08 says before anything is written.
    world::ContentPack probe;
    probe.manifest = {"pack.toml", "name = \"probe\"\n"};
    probe.voxels.push_back({files[0].path, files[0].text});
    for (const BakedFile& b : files) {
        if (b.path.starts_with("textures/")) {
            probe.textures.push_back(b.path.substr(9, b.path.size() - 13));
        }
    }
    world::VoxelRegistry registry;
    std::vector<std::string> errors;
    if (!world::load_voxel_types(std::span(&probe, 1), &registry, &errors)) {
        *error = "the baked types do not load: " + errors[0];
        return VF_ERR_VALIDATION;
    }
    for (const BakedFile& b : files) { // never over someone's own file
        std::string old, ignored;
        const std::string path = pack + "/" + b.path;
        if (b.path.ends_with(".png")) { // its types come first: if they are ours, so are their pictures
            if (platform::file_exists(path) && !platform::file_exists(pack + "/" + files[0].path)) {
                *error = std::format("{} was not made by family.bake: move it or rename the family", path);
                return VF_ERR_ALREADY_EXISTS;
            }
            continue;
        }
        if (platform::file_exists(path) &&
            (!platform::file_read_all(path, &old, kMaxFile, &ignored) || !old.starts_with(kBakedHeader))) {
            *error = std::format("{} was not made by family.bake: move it or rename the block", path);
            return VF_ERR_ALREADY_EXISTS;
        }
    }
    u64 bytes = 0;
    for (const BakedFile& b : files) {
        if (!platform::file_write_atomic(pack + "/" + b.path, b.text, error))
            return VF_ERR_UNKNOWN;
        bytes += b.text.size();
    }
    out.begin_object();
    out.key("files");
    out.begin_array();
    for (const BakedFile& b : files) {
        out.string(b.path);
    }
    out.end_array();
    out.key("types");
    out.u64(f->blocks.types.size());
    out.key("states");
    out.u64(registry.state_count() - 1); // without air
    out.key("bytes");
    out.u64(bytes);
    out.end_object();
    return VF_OK;
}

// ---- stand ----

void write_stand(VfEngine& e, JsonWriter& out, i64 changed) {
    const BlocksRuntime& b = e.blocks;
    u64 count = 0;
    for (const u16 id : b.bench.cells()) {
        count += id != 0;
    }
    out.begin_object();
    if (changed >= 0) {
        out.key("changed");
        out.i64(changed);
    }
    out.key("blocks");
    out.u64(count);
    out.key("models");
    out.begin_array();
    for (const StandModel& m : b.bench.models()) {
        out.begin_object();
        out.key("path");
        out.string(m.path);
        out.key("pos");
        write_vec3(out, m.pos);
        out.key("facing");
        out.string(kDirName[m.facing]);
        if (!m.clip.empty()) {
            out.key("clip");
            out.string(m.clip);
            out.key("frame");
            out.i64(m.frame);
        }
        out.end_object();
    }
    out.end_array();
    out.key("size");
    write_vec3(out, b.bench.size());
    out.key("model");
    out.u64(b.doc);
    out.key("path");
    out.string(b.bench.path);
    out.key("unsaved_changes");
    out.boolean(b.bench.dirty);
    out.key("undo");
    out.u64(b.undo.size());
    out.key("redo");
    out.u64(b.redo.size());
    out.key("hash");
    out.string(std::format("{:016x}", b.bench.hash()));
    out.end_object();
}

// A stand with unsaved work is not thrown away silently.
bool may_replace(VfEngine& e, yyjson_val* p, std::string* error) {
    bool discard = false;
    if (!params::get_bool(p, "discard", false, &discard, error)) {
        return false;
    }
    if (e.blocks.open && e.blocks.bench.dirty && !discard) {
        *error = "the stand has unsaved changes: call bench.save, or pass discard = true";
        return false;
    }
    return true;
}

void forget_stand_history(BlocksRuntime& b) {
    const auto of_bench = [](const BlocksRuntime::Edit& x) { return !x.family; };
    std::erase_if(b.undo, of_bench);
    std::erase_if(b.redo, of_bench);
}

VfResult bench_new(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    IVec3 size = kBenchSize;
    if (!check_keys(p, {"size", "discard"}, error) || !modelcmd::get_vec3(p, "size", &size, error, false))
        return VF_ERR_INVALID_ARG;
    if (std::min({size.x, size.y, size.z}) < 1 || size.x > kMaxBenchSize.x || size.y > kMaxBenchSize.y ||
        size.z > kMaxBenchSize.z) {
        *error = std::format("'size' is at most [{}, {}, {}] blocks", kMaxBenchSize.x, kMaxBenchSize.y,
                             kMaxBenchSize.z);
        return VF_ERR_INVALID_ARG;
    }
    if (!may_replace(e, p, error))
        return VF_ERR_VALIDATION;
    e.blocks.bench.reset(size);
    forget_stand_history(e.blocks);
    e.blocks.open = true;
    sync_stand(e, true);
    write_stand(e, out, -1);
    return VF_OK;
}

VfResult bench_open(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view path_param;
    if (!check_keys(p, {"path", "discard"}, error) || !params::get_str(p, "path", &path_param, error, true))
        return VF_ERR_INVALID_ARG;
    if (!may_replace(e, p, error))
        return VF_ERR_VALIDATION;
    const std::string path = platform::path_absolute(path_param);
    std::string text;
    if (!platform::file_read_all(path, &text, kMaxFile, error)) {
        *error = std::format("{}: {}", path, *error);
        return VF_ERR_UNKNOWN;
    }
    std::vector<std::string> families;
    Bench next(&e.blocks.library);
    if (!Bench::read_families(text, path, &families, error) || !next.from_toml(text, path, error))
        return VF_ERR_VALIDATION;
    const std::string dir = platform::path_parent(path);
    const auto beside = [&](const std::string& f) {
        const std::string near = dir + "/" + f;
        return platform::path_absolute(platform::file_exists(near) ? near : f);
    };
    next.resolve_models(beside);
    for (const std::string& f : families) {
        const std::string file = beside(f);
        const auto& open = e.blocks.library.families();
        if (std::any_of(open.begin(), open.end(), [&](const auto& x) { return x->source.path == file; })) {
            continue; // already open, maybe with edits
        }
        std::string name;
        if (!open_family(e, file, &name, error))
            return VF_ERR_VALIDATION;
    }
    e.blocks.bench = std::move(next);
    forget_stand_history(e.blocks);
    e.blocks.open = true;
    e.blocks.shown_revision = 0; // another table of blocks: show all of it again
    sync_stand(e, true);
    write_stand(e, out, -1);
    return VF_OK;
}

VfResult bench_save(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view path_param;
    if (!check_keys(p, {"path"}, error) || !params::get_str(p, "path", &path_param, error, false))
        return VF_ERR_INVALID_ARG;
    if (!get_stand(e, error))
        return VF_ERR_VALIDATION;
    Bench& b = e.blocks.bench;
    const std::string path = path_param.empty() ? b.path : platform::path_absolute(path_param);
    if (!path.ends_with(kBenchExt)) {
        *error = path.empty() ? "the stand has no file yet: give 'path'"
                              : std::format("a stand is saved as *{}", kBenchExt);
        return VF_ERR_INVALID_ARG;
    }
    for (const u16 id : b.cells()) {
        if (const LoadedFamily* f = b.family(id); f && f->source.path.empty()) {
            *error = std::format(
                "family '{}' has no file: call family.save first, or the stand could not be opened again",
                f->source.name);
            return VF_ERR_VALIDATION;
        }
    }
    const std::string old = std::exchange(b.path, path);
    const std::string text = b.to_toml();
    if (!platform::file_write_atomic(path, text, error)) {
        b.path = old;
        return VF_ERR_UNKNOWN;
    }
    b.dirty = false;
    out.begin_object();
    out.key("path");
    out.string(path);
    out.key("bytes");
    out.u64(text.size());
    out.end_object();
    return VF_OK;
}

VfResult bench_model_add(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view path, facing = "south", clip;
    StandModel m;
    f32 frame = 0;
    if (!check_keys(p, {"path", "pos", "facing", "clip", "frame"}, error) ||
        !params::get_str(p, "path", &path, error, true) || !pos_from(params::get(p, "pos"), &m.pos, error) ||
        !params::get_str(p, "facing", &facing, error, false) ||
        !params::get_str(p, "clip", &clip, error, false) ||
        !modelcmd::get_f32(p, "frame", 0, 0, 1'000'000, &frame, error))
        return VF_ERR_INVALID_ARG;
    const auto dir = std::find(std::begin(kDirName), std::begin(kDirName) + 4, facing);
    if (dir == std::begin(kDirName) + 4) {
        *error = "'facing' is north, east, south or west";
        return VF_ERR_INVALID_ARG;
    }
    if (clip.empty() && frame > 0) {
        *error = "'frame' needs a 'clip'";
        return VF_ERR_INVALID_ARG;
    }
    if (!get_stand(e, error))
        return VF_ERR_VALIDATION;
    m.path = platform::path_absolute(path);
    m.facing = static_cast<u8>(dir - std::begin(kDirName));
    m.clip = clip;
    m.frame = static_cast<i32>(frame);
    PosedModel probe; // refuse a file that could not be shown
    if (!pose_model(e, m, &probe, error) || !e.blocks.bench.add_model(std::move(m), error))
        return VF_ERR_VALIDATION;
    push_block_edit(e.blocks, std::nullopt);
    sync_stand(e, false);
    write_stand(e, out, -1);
    return VF_OK;
}

VfResult bench_model_remove(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    yyjson_val* v = params::get(p, "index");
    if (!check_keys(p, {"index"}, error))
        return VF_ERR_INVALID_ARG;
    if (!yyjson_is_uint(v)) {
        *error = "'index' is the place of the model in the 'models' of bench.info, from 0";
        return VF_ERR_INVALID_ARG;
    }
    if (!get_stand(e, error))
        return VF_ERR_VALIDATION;
    if (!e.blocks.bench.remove_model(yyjson_get_uint(v), error))
        return VF_ERR_NOT_FOUND;
    push_block_edit(e.blocks, std::nullopt);
    sync_stand(e, false);
    write_stand(e, out, -1);
    return VF_OK;
}

VfResult finish_edit(VfEngine& e, bool raw, JsonWriter& out) {
    const u32 changed = e.blocks.bench.commit(raw);
    if (changed > 0) {
        push_block_edit(e.blocks, std::nullopt);
    }
    sync_stand(e, false);
    write_stand(e, out, changed);
    return VF_OK;
}

// Property names written in "block[a=b,c=d]": `orient` leaves them alone.
std::vector<std::string> named_properties(std::string_view block) {
    std::vector<std::string> out;
    usize at = block.find('[');
    while (at != std::string_view::npos) {
        const usize eq = block.find('=', at);
        if (eq == std::string_view::npos) {
            break;
        }
        out.emplace_back(block.substr(at + 1, eq - at - 1));
        at = block.find(',', eq);
    }
    return out;
}

bool dir_from(std::string_view s, u32 count, u8* out) {
    for (u8 d = 0; d < count; ++d) {
        if (s == kDirName[d]) {
            *out = d;
            return true;
        }
    }
    return false;
}

VfResult bench_place(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view look = "north", face = "up";
    f32 hit_y = 0;
    bool raw = false;
    if (!check_keys(p, {"cells", "look", "face", "hit_y", "raw"}, error) ||
        !params::get_str(p, "look", &look, error, false) ||
        !params::get_str(p, "face", &face, error, false) ||
        !modelcmd::get_f32(p, "hit_y", 0, 0, 1, &hit_y, error) ||
        !params::get_bool(p, "raw", false, &raw, error))
        return VF_ERR_INVALID_ARG;
    if (!get_stand(e, error))
        return VF_ERR_VALIDATION;
    Placement how;
    how.hit_y = hit_y;
    if (!dir_from(look, 4, &how.look) || !dir_from(face, 6, &how.face)) {
        *error = "'look' is north, east, south or west; 'face' also up or down";
        return VF_ERR_INVALID_ARG;
    }
    yyjson_val* cells = params::get(p, "cells");
    if (!yyjson_is_arr(cells) || yyjson_arr_size(cells) == 0 || yyjson_arr_size(cells) > kMaxCells) {
        *error = "'cells' must be [{ pos: [x, y, z], block: \"family:block[property=value]\" }]";
        return VF_ERR_INVALID_ARG;
    }
    Bench& b = e.blocks.bench;
    b.begin();
    usize i, n;
    yyjson_val* v;
    yyjson_arr_foreach(cells, i, n, v) {
        IVec3 pos;
        std::string_view name;
        const LoadedFamily* f = nullptr;
        Cell c;
        bool ok = yyjson_is_obj(v) && check_keys(v, {"pos", "block"}, error) &&
                  pos_from(yyjson_obj_get(v, "pos"), &pos, error) &&
                  params::get_str(v, "block", &name, error, true);
        if (ok && name == "air") {
            ok = b.inside(pos);
            if (ok) {
                b.erase(pos);
            } else {
                *error = "'pos' is outside the stand";
            }
        } else if (ok) {
            ok = e.blocks.library.resolve(name, &f, &c, error);
            if (ok) {
                const std::vector<std::string> fixed = named_properties(name);
                orient(*c.type, how, fixed, &c.state);
                ok = b.place(pos, *f, c, error);
            }
        }
        if (!ok) {
            b.rollback();
            *error = std::format("cells[{}]: {}", i, *error);
            return VF_ERR_INVALID_ARG;
        }
    }
    return finish_edit(e, raw, out);
}

VfResult bench_fill(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    IBox box;
    std::string_view name;
    if (!check_keys(p, {"min", "max", "block"}, error) || !params::get_str(p, "block", &name, error, true) ||
        !modelcmd::get_box(p, &box, error, true))
        return VF_ERR_INVALID_ARG;
    if (!get_stand(e, error))
        return VF_ERR_VALIDATION;
    Bench& b = e.blocks.bench;
    if (!b.inside(box.min) || !b.inside(box.max)) {
        *error = "the box leaves the stand";
        return VF_ERR_INVALID_ARG;
    }
    const LoadedFamily* f = nullptr;
    Cell c;
    if (name != "air" && !e.blocks.library.resolve(name, &f, &c, error))
        return VF_ERR_NOT_FOUND;
    if (c.type && c.type->tall >= 0) {
        *error = "a block of two halves is placed with bench.place";
        return VF_ERR_INVALID_ARG;
    }
    b.begin();
    for (i32 y = box.min.y; y <= box.max.y; ++y) {
        for (i32 z = box.min.z; z <= box.max.z; ++z) {
            for (i32 x = box.min.x; x <= box.max.x; ++x) {
                if (!c.type) {
                    b.erase({x, y, z});
                } else if (!b.place({x, y, z}, *f, c, error)) {
                    b.rollback();
                    return VF_ERR_INVALID_ARG;
                }
            }
        }
    }
    return finish_edit(e, false, out);
}

VfResult bench_clear(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    if (!get_stand(e, error))
        return VF_ERR_VALIDATION;
    if (!e.blocks.bench.layout({}, error)) // an empty layout: labels and size go too, in one step
        return VF_ERR_VALIDATION;
    push_block_edit(e.blocks, std::nullopt);
    sync_stand(e, false);
    write_stand(e, out, -1);
    return VF_OK;
}

VfResult bench_layout(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"family"}, error))
        return VF_ERR_INVALID_ARG;
    std::vector<const LoadedFamily*> families;
    if (params::get(p, "family")) {
        const LoadedFamily* f = get_family(e, p, error);
        if (!f)
            return VF_ERR_NOT_FOUND;
        families.push_back(f);
    } else {
        for (const auto& f : e.blocks.library.families()) {
            families.push_back(f.get());
        }
    }
    if (families.empty()) {
        *error = "no open family: call family.new or family.open first";
        return VF_ERR_VALIDATION;
    }
    if (!e.blocks.bench.layout(families, error))
        return VF_ERR_VALIDATION;
    e.blocks.open = true;
    push_block_edit(e.blocks, std::nullopt);
    sync_stand(e, true);
    viewport_frame_model(e);
    out.begin_object();
    out.key("groups");
    out.begin_array();
    for (const Label& l : e.blocks.bench.labels) {
        out.begin_object();
        out.key("name");
        out.string(l.text);
        out.key("pos");
        write_vec3(out, l.pos);
        out.end_object();
    }
    out.end_array();
    out.key("stand");
    write_stand(e, out, -1);
    out.end_object();
    return VF_OK;
}

VfResult bench_interact(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    IVec3 pos;
    if (!check_keys(p, {"pos"}, error) || !pos_from(params::get(p, "pos"), &pos, error))
        return VF_ERR_INVALID_ARG;
    if (!get_stand(e, error))
        return VF_ERR_VALIDATION;
    e.blocks.bench.begin();
    if (!e.blocks.bench.interact(pos, error)) {
        e.blocks.bench.rollback();
        return VF_ERR_INVALID_ARG;
    }
    return finish_edit(e, false, out);
}

VfResult bench_history(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error, bool forward) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    if (!undo_block_edit(e.blocks, forward, error))
        return VF_ERR_VALIDATION;
    sync_stand(e, false);
    write_stand(e, out, -1);
    return VF_OK;
}
VfResult bench_undo(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    return bench_history(e, p, out, error, false);
}
VfResult bench_redo(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    return bench_history(e, p, out, error, true);
}

VfResult bench_show(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"mannequin"}, error) ||
        !params::get_bool(p, "mannequin", e.blocks.mannequin, &e.blocks.mannequin, error))
        return VF_ERR_INVALID_ARG;
    if (!get_stand(e, error))
        return VF_ERR_VALIDATION;
    e.blocks.shown_revision = 0; // models may have been edited since: read their files again
    sync_stand(e, true);
    write_stand(e, out, -1);
    return VF_OK;
}

VfResult bench_inspect(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    IVec3 pos;
    if (!check_keys(p, {"pos"}, error) || !pos_from(params::get(p, "pos"), &pos, error))
        return VF_ERR_INVALID_ARG;
    if (!get_stand(e, error))
        return VF_ERR_VALIDATION;
    const Bench& b = e.blocks.bench;
    if (!b.inside(pos)) {
        *error = "'pos' is outside the stand";
        return VF_ERR_INVALID_ARG;
    }
    const u16 id = b.id(pos);
    const Cell c = b.cell(id);
    out.begin_object();
    out.key("block");
    out.string(id == 0 ? std::string("air") : b.name(id));
    if (c.type) {
        out.key("shape");
        out.string(c.type->shape.name);
        out.key("state");
        out.begin_object();
        for (usize i = 0; i < c.type->props().size(); ++i) {
            out.key(c.type->props()[i].name);
            out.string(c.type->value(c.state, static_cast<i32>(i)));
        }
        out.end_object();
        Cell near[6];
        b.neighbours(pos, near);
        std::vector<std::string> trace;
        u32 next = 0;
        const Outcome o = apply_rules(c, near, &next, &trace);
        out.key("rules");
        write_strings(out, trace);
        out.key("settled");
        out.boolean(o == Outcome::Same);
        const StateGeometry& g = c.type->states[c.state];
        out.key("height");
        out.u64(g.height);
        out.key("full_faces");
        out.begin_array();
        for (u8 d = 0; d < 6; ++d) {
            if ((g.full_faces >> d) & 1) {
                out.string(kDirName[d]);
            }
        }
        out.end_array();
        out.key("boxes");
        out.begin_array();
        for (const Box& x : g.boxes) {
            out.begin_object();
            out.key("element");
            out.string(c.type->shape.elements[x.element].name);
            out.key("from");
            write_vec3(out, x.from);
            out.key("to");
            write_vec3(out, x.to);
            out.end_object();
        }
        out.end_array();
    }
    out.end_object();
    return VF_OK;
}

VfResult bench_check(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"family"}, error))
        return VF_ERR_INVALID_ARG;
    const LoadedFamily* only = nullptr;
    if (params::get(p, "family")) {
        only = get_family(e, p, error);
        if (!only)
            return VF_ERR_NOT_FOUND;
    } else if (!get_stand(e, error)) {
        return VF_ERR_VALIDATION;
    }
    const CheckReport r = e.blocks.bench.check(only);
    const u64 errors = static_cast<u64>(
        std::count_if(r.issues.begin(), r.issues.end(), [](const Issue& i) { return i.error; }));
    out.begin_object();
    out.key("ok");
    out.boolean(errors == 0);
    out.key("errors");
    out.u64(errors);
    out.key("warnings");
    out.u64(r.issues.size() - errors);
    out.key("types");
    out.u64(r.blocks);
    out.key("states");
    out.u64(r.states);
    out.key("cells");
    out.u64(r.cells);
    constexpr usize kMaxIssues = 200;
    out.key("issues");
    out.begin_array();
    for (usize i = 0; i < std::min(r.issues.size(), kMaxIssues); ++i) {
        const Issue& x = r.issues[i];
        out.begin_object();
        out.key("severity");
        out.string(x.error ? "error" : "warning");
        out.key("code");
        out.string(x.code);
        out.key("block");
        out.string(x.block);
        if (x.has_pos) {
            out.key("pos");
            write_vec3(out, x.pos);
        }
        out.key("message");
        out.string(x.message);
        out.end_object();
    }
    out.end_array();
    out.key("coverage");
    out.begin_array();
    for (const CheckReport::Coverage& c : r.coverage) {
        out.begin_object();
        out.key("block");
        out.string(c.block);
        out.key("shown");
        out.u64(c.shown);
        out.key("states");
        out.u64(c.states);
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult bench_ascii(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    u64 y = 0;
    if (!check_keys(p, {"y"}, error) || !params::get_u64(p, "y", 0, 0, 255, &y, error))
        return VF_ERR_INVALID_ARG;
    if (!get_stand(e, error))
        return VF_ERR_VALIDATION;
    const Bench& b = e.blocks.bench;
    if (static_cast<i32>(y) >= b.size().y) {
        *error = std::format("'y' must be 0..{}", b.size().y - 1);
        return VF_ERR_INVALID_ARG;
    }
    constexpr std::string_view kChars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    std::map<const BlockType*, char> legend;
    std::vector<std::string> names; // in order of appearance
    out.begin_object();
    out.key("axes");
    out.string("columns x+ (east), rows z+ (south)");
    out.key("rows");
    out.begin_array();
    for (i32 z = 0; z < b.size().z; ++z) {
        std::string row;
        for (i32 x = 0; x < b.size().x; ++x) {
            const u16 id = b.id({x, static_cast<i32>(y), z});
            const Cell c = b.cell(id);
            if (!c.type) {
                row += id == 0 ? '.' : '?';
                continue;
            }
            const auto [it, added] =
                legend.try_emplace(c.type, kChars[std::min(names.size(), kChars.size() - 1)]);
            if (added) {
                names.push_back(b.family(id)->source.name + ":" + c.type->name);
            }
            row += it->second;
        }
        out.string(row);
    }
    out.end_array();
    out.key("legend");
    out.begin_object();
    for (usize i = 0; i < names.size(); ++i) {
        const std::string key(1, kChars[std::min(i, kChars.size() - 1)]);
        out.key(key);
        out.string(names[i]);
    }
    out.end_object();
    out.end_object();
    return VF_OK;
}

VfResult bench_info(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    if (!get_stand(e, error))
        return VF_ERR_VALIDATION;
    write_stand(e, out, -1);
    return VF_OK;
}

} // namespace

#define VF_B_FAMILY R"j("family":{"type":"string","description":"family name (default: the only open one)"})j"
#define VF_B_POS                                                                                             \
    R"j("pos":{"type":"array","items":{"type":"integer"},"minItems":3,"maxItems":3,"description":"[x, y, z] in blocks"})j"
#define VF_B_PARAMS                                                                                          \
    R"j("params":{"type":"object","additionalProperties":{"type":["integer","null"]},"description":"shape parameters in voxels, 1/16 of a block; null: the default"})j"
#define VF_B_MATERIAL                                                                                        \
    R"j("material":{"type":"object","description":"slot -> { pattern: solid|planks|log|stone|bricks, color: #rrggbb, color2 } or { model: 16x16x16 .vfmodel.toml }; null removes the slot"})j"

void register_blocks_commands(VfEngine& e) {
    constexpr u32 kAi = VF_CMD_FLAG_AI_EXPOSED;
    constexpr const char* kNone = R"({"type":"object","properties":{},"additionalProperties":false})";
    const NativeCommandDesc list[] = {
        {"shape.list", CmdKind::Query, kAi,
         "Shape templates of block families: stairs, fence, door, ... with their states, parameters (in 1/16 "
         "of a "
         "block) and tags. With `shape`: one of them, also its neighbour rules and material slots.",
         R"({"type":"object","properties":{"shape":{"type":"string"}},"additionalProperties":false})",
         shape_list},
        {"shape.load", CmdKind::Command, kAi,
         "Adds a shape template from a .vfshape.toml file, or replaces the one of the same name; open "
         "families that "
         "use it are rebuilt.",
         R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"],"additionalProperties":false})",
         shape_load},
        {"shape.preview", CmdKind::Command, kAi,
         "Opens one state of a shape as a new model: a part per element, the palette named by material "
         "slots. To draw "
         "a template by hand, change it, save it as a model and name the file in `model` of a .vfshape.toml.",
         R"({"type":"object","properties":{"shape":{"type":"string"},)" VF_B_PARAMS
         R"(,"state":{"type":"string","description":"facing=east,half=top; the rest at defaults"}},"required":["shape"],"additionalProperties":false})",
         shape_preview},
        {"family.new", CmdKind::Command, kAi,
         "Makes a block family: one material in many shapes. By default a block, slab, stairs, fence, gate, "
         "wall and "
         "tile of planks. Blocks are named <family>_<shape>.",
         R"({"type":"object","properties":{"name":{"type":"string"},"pattern":{"type":"string","enum":["solid","planks","log","stone","bricks"],"default":"planks"},"color":{"type":"string","description":"#rrggbb"},"color2":{"type":"string","description":"seams, bark or mortar"},)" VF_B_MATERIAL
         "," VF_B_PARAMS
         R"(,"shapes":{"type":"array","items":{"type":"string"},"description":"see shape.list"}},"required":["name"],"additionalProperties":false})",
         family_new},
        {"family.list", CmdKind::Query, kAi, "Open block families and their blocks.", kNone, family_list},
        {"family.info", CmdKind::Query, kAi,
         "A family in detail: material, and for every block its properties, parameters, tags and neighbour "
         "rules.",
         R"({"type":"object","properties":{)" VF_B_FAMILY R"(},"additionalProperties":false})", family_info},
        {"family.open", CmdKind::Command, kAi, "Opens a family file (.vfblocks.toml).",
         R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"],"additionalProperties":false})",
         family_open},
        {"family.save", CmdKind::Command, kAi, "Saves a family as .vfblocks.toml (default: its own file).",
         R"({"type":"object","properties":{)" VF_B_FAMILY
         R"(,"path":{"type":"string"}},"additionalProperties":false})",
         family_save},
        {"family.close", CmdKind::Command, kAi,
         "Closes a family. Its blocks on the stand turn into magenta cubes until it is opened again.",
         R"({"type":"object","properties":{)" VF_B_FAMILY R"(},"additionalProperties":false})", family_close},
        {"family.set", CmdKind::Command, kAi,
         "Changes the material of a family and the parameters of all its blocks; every block and the stand "
         "follow. "
         "Only the given keys change.",
         R"({"type":"object","properties":{)" VF_B_FAMILY "," VF_B_MATERIAL "," VF_B_PARAMS
         R"(},"additionalProperties":false})",
         family_set},
        {"family.put", CmdKind::Command, kAi,
         "Adds a block to a family (`shape`), or changes one (`block`): its parameters, allowed values of "
         "properties, "
         "tags and neighbour rules. `tags` and `rules` replace those of the shape; null brings them back. "
         "Rules: "
         "connect_sides {tags, full_face}, stair_corner, in_line {property, tags}, pair {property}, orient "
         "{facing: "
         "look|look_opposite|face, half: hit, axis: face}.",
         R"({"type":"object","properties":{)" VF_B_FAMILY
         R"(,"block":{"type":"string","description":"the block to change"},"shape":{"type":"string"},"name":{"type":"string","description":"new name; <family>_<shape> without one"},)" VF_B_PARAMS
         R"(,"values":{"type":"object","description":"property -> values it keeps, {\"half\":[\"bottom\",\"top\"]}"},"tags":{"type":["array","null"],"items":{"type":"string"}},"rules":{"type":["array","null"],"items":{"type":"object"}}},"additionalProperties":false})",
         family_put},
        {"family.remove", CmdKind::Command, kAi, "Removes a block from a family.",
         R"({"type":"object","properties":{)" VF_B_FAMILY
         R"(,"block":{"type":"string"}},"required":["block"],"additionalProperties":false})",
         family_remove},
        {"family.bake", CmdKind::Command, kAi,
         "Writes a family into a content pack in the runtime form: voxels/<family>.toml (types and states) "
         "and "
         "models/<block>.toml (boxes with conditions). Overwrites only files it made itself.",
         R"({"type":"object","properties":{)" VF_B_FAMILY
         R"(,"pack":{"type":"string","description":"folder with pack.toml"}},"required":["pack"],"additionalProperties":false})",
         family_bake},
        {"bench.new", CmdKind::Command, kAi,
         "Opens an empty test stand for blocks (default 24 x 12 x 24) and shows it. x east, y up, z south. "
         "An unsaved "
         "stand is replaced only with discard = true.",
         R"({"type":"object","properties":{"size":{"type":"array","items":{"type":"integer"},"minItems":3,"maxItems":3},"discard":{"type":"boolean","default":false}},"additionalProperties":false})",
         bench_new},
        {"bench.open", CmdKind::Command, kAi, "Opens a stand (.vfbench.toml) and the families it uses.",
         R"({"type":"object","properties":{"path":{"type":"string"},"discard":{"type":"boolean","default":false}},"required":["path"],"additionalProperties":false})",
         bench_open},
        {"bench.save", CmdKind::Command, kAi, "Saves the stand as .vfbench.toml (default: its own file).",
         R"({"type":"object","properties":{"path":{"type":"string"}},"additionalProperties":false})",
         bench_save},
        {"bench.info", CmdKind::Query, kAi, "The stand: size, number of blocks, models, file, hash.", kNone,
         bench_info},
        {"bench.show", CmdKind::Control, kAi,
         "Shows the stand in the viewport (its tab may have been closed); mannequin puts a 1.8 m figure next "
         "to it.",
         R"({"type":"object","properties":{"mannequin":{"type":"boolean"}},"additionalProperties":false})",
         bench_show},
        {"bench.place", CmdKind::Command, kAi,
         "Places blocks (\"air\" removes) as a person would: `look` (where the person looks), `face` (the "
         "clicked side) "
         "and `hit_y` turn the block by its rules, unless the state names the property. Neighbours adapt: "
         "fences "
         "join, stairs make corners, doors take both halves. raw = true: exactly the given states, no rules.",
         R"({"type":"object","properties":{"cells":{"type":"array","items":{"type":"object","properties":{)" VF_B_POS
         R"(,"block":{"type":"string","description":"family:block[property=value,...] or air"}},"required":["pos","block"]}},"look":{"type":"string","enum":["north","east","south","west"],"default":"north"},"face":{"type":"string","enum":["north","east","south","west","up","down"],"default":"up"},"hit_y":{"type":"number","minimum":0,"maximum":1,"default":0},"raw":{"type":"boolean","default":false}},"required":["cells"],"additionalProperties":false})",
         bench_place},
        {"bench.model.add", CmdKind::Command, kAi,
         "Puts a voxel model (a character, a chest) on the floor of a block, turned to `facing`, at rest or "
         "as it "
         "is at `frame` of `clip`. Neighbour rules do not see it. bench.show reads changed files again.",
         R"({"type":"object","properties":{"path":{"type":"string","description":"*.vfmodel.toml"},)" VF_B_POS
         R"(,"facing":{"type":"string","enum":["north","east","south","west"],"default":"south"},"clip":{"type":"string"},"frame":{"type":"integer","minimum":0,"default":0}},"required":["path","pos"],"additionalProperties":false})",
         bench_model_add},
        {"bench.model.remove", CmdKind::Command, kAi, "Takes a model off the stand.",
         R"({"type":"object","properties":{"index":{"type":"integer","minimum":0,"description":"place in the models of bench.info"}},"required":["index"],"additionalProperties":false})",
         bench_model_remove},
        {"bench.fill", CmdKind::Command, kAi,
         "Fills a box of the stand (min, max inclusive) with a block or air.",
         R"({"type":"object","properties":{)" VF_M_VEC3("min", "corner in blocks") "," VF_M_VEC3(
             "max",
             "opposite corner, inclusive") R"(,"block":{"type":"string"}},"required":["min","max","block"],"additionalProperties":false})",
         bench_fill},
        {"bench.clear", CmdKind::Command, kAi, "Empties the stand (one undo step).", kNone, bench_clear},
        {"bench.layout", CmdKind::Command, kAi,
         "Clears the stand and arranges what checks the blocks of a family (default: of all open ones): "
         "their free "
         "states, fences and walls in lines, corners, T and crosses, next to full blocks and gates, stairs "
         "in inner "
         "and outer rings. The stand grows if needed. One undo step.",
         R"({"type":"object","properties":{"family":{"type":"string"}},"additionalProperties":false})",
         bench_layout},
        {"bench.interact", CmdKind::Command, kAi, "Uses a block: opens a door or a gate, presses a button.",
         R"({"type":"object","properties":{)" VF_B_POS
         R"(},"required":["pos"],"additionalProperties":false})",
         bench_interact},
        {"bench.inspect", CmdKind::Query, kAi,
         "A block of the stand: its state, which rules fired and why, covered sides, boxes.",
         R"({"type":"object","properties":{)" VF_B_POS
         R"(},"required":["pos"],"additionalProperties":false})",
         bench_inspect},
        {"bench.check", CmdKind::Query, kAi,
         "Looks for mistakes: in every state of the families on the stand (or of `family`) empty or badly "
         "turned "
         "geometry, slots that flicker, low collision; on the stand one-sided connections, lost door halves, "
         "unknown "
         "blocks. `coverage`: how many states of each block the stand shows.",
         R"({"type":"object","properties":{"family":{"type":"string"}},"additionalProperties":false})",
         bench_check},
        {"bench.ascii_slice", CmdKind::Query, kAi, "A layer of the stand as text, a character per block.",
         R"({"type":"object","properties":{"y":{"type":"integer","minimum":0,"default":0}},"additionalProperties":false})",
         bench_ascii},
        {"bench.undo", CmdKind::Command, kAi, "Undoes the last change of the stand or of a family.", kNone,
         bench_undo},
        {"bench.redo", CmdKind::Command, kAi, "Repeats what bench.undo took back.", kNone, bench_redo},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
