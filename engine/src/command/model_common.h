#pragma once

// Shared by the model command files (builtin_model.cpp, builtin_modifier.cpp): parameters that name
// a model, a part or a colour, the undo wrapper and schema fragments.
#include "app/engine.h"
#include "command/commands.h"
#include "command/params.h"
#include "model/evaluate.h"
#include "model/model.h"
#include "model/ops.h"
#include "model/session.h"

#include <format>
#include <string>
#include <yyjson.h>

namespace vf::modelcmd {

using model::Document;
using model::EditMode;
using model::Model;
using model::Part;
using params::check_keys;

inline constexpr const char* kNoModel = "no open model: call model.new (or model.open) first";

// ---- parameter parsing ----

inline bool parse_i32(yyjson_val* v, i32 lo, i32 hi, i32* out) {
    if (!v || !yyjson_is_int(v)) {
        return false;
    }
    const i64 x = yyjson_get_sint(v);
    if (x < lo || x > hi) {
        return false;
    }
    *out = static_cast<i32>(x);
    return true;
}

inline bool vec3_from(yyjson_val* v, IVec3* out) {
    if (!v || !yyjson_is_arr(v) || yyjson_arr_size(v) < 3) {
        return false;
    }
    constexpr i32 kLo = -model::kModelCoordLimit, kHi = model::kModelCoordLimit - 1;
    return parse_i32(yyjson_arr_get(v, 0), kLo, kHi, &out->x) &&
           parse_i32(yyjson_arr_get(v, 1), kLo, kHi, &out->y) &&
           parse_i32(yyjson_arr_get(v, 2), kLo, kHi, &out->z);
}

inline bool get_vec3(yyjson_val* p, const char* key, IVec3* out, std::string* error, bool required = true) {
    yyjson_val* v = params::get(p, key);
    if (!v) {
        if (required) {
            *error = std::format("missing required parameter '{}' ([x, y, z])", key);
        }
        return !required;
    }
    if (!vec3_from(v, out) || yyjson_arr_size(v) != 3) {
        *error = std::format("'{}' must be [x, y, z] with integers in {}..{}", key, -model::kModelCoordLimit,
                             model::kModelCoordLimit - 1);
        return false;
    }
    return true;
}

// `min` and `max` (corners in any order, inclusive). *given = false if both are absent and optional.
inline bool get_box(yyjson_val* p, IBox* out, std::string* error, bool required, bool* given = nullptr) {
    const bool has_min = params::get(p, "min") != nullptr, has_max = params::get(p, "max") != nullptr;
    if (given) {
        *given = has_min || has_max;
    }
    if (!required && !has_min && !has_max) {
        return true;
    }
    IVec3 a, b;
    if (!get_vec3(p, "min", &a, error) || !get_vec3(p, "max", &b, error)) {
        return false;
    }
    *out = IBox{min3(a, b), max3(a, b)};
    return true;
}

inline bool get_axis(yyjson_val* p, const char* key, i32 def, i32* out, std::string* error) {
    std::string_view s;
    if (!params::get_str(p, key, &s, error, false)) {
        return false;
    }
    if (s.empty()) {
        *out = def;
        return true;
    }
    if (s != "x" && s != "y" && s != "z") {
        *error = std::format("'{}' must be \"x\", \"y\" or \"z\"", key);
        return false;
    }
    *out = s[0] - 'x';
    return true;
}

inline bool get_f32(yyjson_val* p, const char* key, f32 def, f32 lo, f32 hi, f32* out, std::string* error) {
    yyjson_val* v = params::get(p, key);
    if (!v) {
        *out = def;
        return true;
    }
    if (!yyjson_is_num(v) || yyjson_get_num(v) < lo || yyjson_get_num(v) > hi) {
        *error = std::format("'{}' must be a number in {}..{}", key, lo, hi);
        return false;
    }
    *out = static_cast<f32>(yyjson_get_num(v));
    return true;
}

inline Document* get_doc(VfEngine& e, yyjson_val* p, std::string* error) {
    yyjson_val* v = params::get(p, "model");
    if (!v) {
        Document* d = e.models.active();
        if (!d) {
            *error = kNoModel;
        }
        return d;
    }
    if (!yyjson_is_uint(v)) {
        *error = "'model' must be a model id (see model.list)";
        return nullptr;
    }
    Document* d = e.models.find(static_cast<u32>(yyjson_get_uint(v)));
    if (!d) {
        *error = std::format("no open model with id {} (see model.list)", yyjson_get_uint(v));
    }
    return d;
}

inline Part* part_from(Document& d, yyjson_val* v, std::string* error) {
    Part* part = nullptr;
    if (yyjson_is_uint(v)) {
        part = d.model.find_part(static_cast<u32>(yyjson_get_uint(v)));
    } else if (yyjson_is_str(v)) {
        part = d.model.find_part(std::string_view(yyjson_get_str(v), yyjson_get_len(v)));
    } else {
        *error = "a part is referred to by id (integer) or name (string)";
        return nullptr;
    }
    if (!part) {
        *error = std::format("no part {} in model '{}' (see model.part.list)",
                             yyjson_is_str(v) ? std::format("'{}'", yyjson_get_str(v))
                                              : std::to_string(yyjson_get_uint(v)),
                             d.model.name);
    }
    return part;
}

// The part an edit goes to: `part` or the active part; locked parts are refused.
inline Part* get_edit_part(Document& d, yyjson_val* p, std::string* error) {
    yyjson_val* v = params::get(p, "part");
    Part* part = v ? part_from(d, v, error) : d.model.find_part(d.active_part);
    if (!part) {
        if (!v) {
            *error = "the model has no active part: add one with model.part.add";
        }
        return nullptr;
    }
    if (part->locked) {
        *error = std::format(
            "part '{}' is locked: unlock it with model.part.set {{\"part\": \"{}\", \"locked\": false}}",
            part->name, part->name);
        return nullptr;
    }
    if (d.history.recording()) {
        d.history.track(*part);
    }
    return part;
}

// Wraps an editing command into one undo step: brick writes of tracked parts (get_edit_part) and
// metadata changes (palette, parts) become a history entry labelled with the command name.
template <NativeHandler H>
VfResult recorded(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string ignored;
    Document* d = get_doc(e, p, &ignored);
    if (!d) {
        return H(e, p, out, error); // reports the error itself
    }
    d->history.begin(*d, e.command_name, e.command_source, params_to_json(p));
    const VfResult r = H(e, p, out, error);
    if (r != VF_OK) {
        d->history.discard_group_command(); // a failed command is not replayed by recipe.record
    }
    if (d->history.end(*d)) {
        d->dirty = true;
    }
    return r;
}

// The part the selection belongs to, for an edit (must exist and be unlocked).
inline Part* get_selection_part(Document& d, std::string* error) {
    if (d.selection.count() == 0) {
        *error = "nothing is selected: use model.select first";
        return nullptr;
    }
    Part* part = d.model.find_part(d.selection.part);
    if (!part) {
        *error = "the selected part no longer exists: select again";
        return nullptr;
    }
    if (part->locked) {
        *error = std::format("part '{}' is locked", part->name);
        return nullptr;
    }
    if (d.history.recording()) {
        d.history.track(*part);
    }
    return part;
}

// Queries show parts with their modifiers applied: brings the results up to date first.
inline void refresh(VfEngine& e, Document& d) {
    model::evaluate(d.model, &e.jobs);
}

// Queries look at the whole model (visible parts) unless `part` names one; "*" = whole model.
inline bool get_view_part(Document& d, yyjson_val* p, const Part** out, std::string* error) {
    yyjson_val* v = params::get(p, "part");
    *out = nullptr;
    if (!v || (yyjson_is_str(v) && std::string_view(yyjson_get_str(v)) == "*")) {
        return true;
    }
    *out = part_from(d, v, error);
    return *out != nullptr;
}

// A colour: palette index, palette name, "empty" (0) or "#rrggbb[aa]" (found or appended).
inline bool color_from(Document& d, yyjson_val* v, const char* what, u16* out, std::string* error) {
    Model& m = d.model;
    if (v && yyjson_is_uint(v)) {
        const u64 i = yyjson_get_uint(v);
        if (i >= m.palette.size()) {
            *error = std::format("{}: palette index {} out of range 0..{} (see model.palette.get)", what, i,
                                 m.palette.size() - 1);
            return false;
        }
        *out = static_cast<u16>(i);
        return true;
    }
    if (v && yyjson_is_str(v)) {
        const std::string_view s(yyjson_get_str(v), yyjson_get_len(v));
        if (s == "empty") {
            *out = 0;
            return true;
        }
        if (!s.empty() && s[0] == '#') {
            u8 r, g, b, a;
            if (!model::parse_hex_color(s, &r, &g, &b, &a)) {
                *error = std::format("{}: '{}' is not a colour: use \"#rrggbb\" or \"#rrggbbaa\"", what, s);
                return false;
            }
            const u32 i = m.find_or_add_rgba(r, g, b, a);
            if (i == 0) {
                *error = std::format("{}: the palette is full ({} entries)", what, model::kMaxPalette);
                return false;
            }
            *out = static_cast<u16>(i);
            return true;
        }
        const u32 i = m.find_color(s);
        if (i == 0) {
            *error = std::format(
                "{}: no palette colour named '{}' (see model.palette.get, or use \"#rrggbb\")", what, s);
            return false;
        }
        *out = static_cast<u16>(i);
        return true;
    }
    *error = std::format("{}: a colour is a palette index, a palette name, \"empty\" or \"#rrggbb\"", what);
    return false;
}

inline bool get_color(Document& d, yyjson_val* p, const char* key, u16* out, std::string* error,
                      bool required) {
    yyjson_val* v = params::get(p, key);
    if (!v) {
        if (required) {
            *error = std::format("missing required parameter '{}' (palette index, name or \"#rrggbb\")", key);
        }
        return !required;
    }
    return color_from(d, v, key, out, error);
}

// `mode` and `color` of an edit; color is required unless the mode is remove.
inline bool get_mode_color(Document& d, yyjson_val* p, EditMode* mode, u16* color, std::string* error) {
    std::string_view s = "add";
    if (!params::get_str(p, "mode", &s, error, false)) {
        return false;
    }
    if (!model::parse_edit_mode(s, mode)) {
        *error = "'mode' must be \"add\", \"remove\" or \"paint\"";
        return false;
    }
    *color = 0;
    return get_color(d, p, "color", color, error, *mode != EditMode::Remove);
}

inline void write_vec3(JsonWriter& out, IVec3 v) {
    out.begin_array();
    out.i64(v.x);
    out.i64(v.y);
    out.i64(v.z);
    out.end_array();
}

inline void write_box(JsonWriter& out, const IBox& b) {
    if (b.empty()) {
        out.null();
        return;
    }
    out.begin_object();
    out.key("min");
    write_vec3(out, b.min);
    out.key("max");
    write_vec3(out, b.max);
    out.key("size");
    write_vec3(out, b.size());
    out.end_object();
}

inline void write_edit(JsonWriter& out, Document& d, const Part& part, u64 changed) {
    if (changed > 0) {
        d.dirty = true;
    }
    out.begin_object();
    out.key("changed");
    out.u64(changed);
    out.key("part");
    out.string(part.name);
    out.key("part_voxels");
    out.u64(part.volume.count());
    out.end_object();
}

inline u64 box_bricks(const IBox& b) {
    const IVec3 b0 = voxel::brick_of(b.min), b1 = voxel::brick_of(b.max);
    return static_cast<u64>(b1.x - b0.x + 1) * static_cast<u64>(b1.y - b0.y + 1) *
           static_cast<u64>(b1.z - b0.z + 1);
}

inline bool check_volume(const IBox& b, u64 max, const char* what, std::string* error) {
    if (static_cast<u64>(b.volume()) > max) {
        *error = std::format("{}: the box has {} voxels, the limit is {}: split the operation", what,
                             b.volume(), max);
        return false;
    }
    return true;
}

} // namespace vf::modelcmd

#define VF_M_MODEL                                                                                           \
    R"j("model":{"type":"integer","minimum":1,"description":"model id (default: the active model)"})j"
#define VF_M_PART_EDIT                                                                                       \
    R"j("part":{"type":["integer","string"],"description":"part id or name (default: the active part)"})j"
#define VF_M_PART_VIEW                                                                                       \
    R"j("part":{"type":["integer","string"],"description":"part id or name; default or \"*\": all visible parts"})j"
#define VF_M_VEC3(name, doc)                                                                                 \
    "\"" name "\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"},\"minItems\":3,\"maxItems\":3,"       \
    "\"description\":\"" doc "\"}"
#define VF_M_COLOR(name)                                                                                     \
    "\"" name "\":{\"type\":[\"integer\",\"string\"],\"description\":\"palette index, palette name, "        \
    "\\\"empty\\\" or \\\"#rrggbb[aa]\\\" (added to the palette if new)\"}"
#define VF_M_MODE                                                                                            \
    R"j("mode":{"type":"string","enum":["add","remove","paint"],"default":"add","description":"add: write colour; remove: erase; paint: recolour non-empty voxels"})j"
#define VF_M_AXIS(name, def)                                                                                 \
    "\"" name "\":{\"type\":\"string\",\"enum\":[\"x\",\"y\",\"z\"],\"default\":\"" def "\"}"
