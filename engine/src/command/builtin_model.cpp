// Built-in voxel model commands and queries: model.* (phase 3, editor core E0).
// Thin layer: parse and validate params, call model/, write the result.
// docs/architecture/11-voxel-editor.md, "Что получает ИИ-агент".
#include "app/engine.h"
#include "app/viewport.h"
#include "command/commands.h"
#include "command/params.h"
#include "model/file.h"
#include "model/model.h"
#include "model/ops.h"
#include "model/recipe.h"
#include "model/session.h"
#include "model/vox.h"
#include "platform/platform.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

using model::Document;
using model::EditMode;
using model::Model;
using model::Part;
using params::check_keys;

constexpr u64 kMaxSetVoxels = 1'000'000;
constexpr u64 kMaxBoxBricks = 262'144;        // fill_box: 64³ bricks (2048³ voxels)
constexpr u64 kMaxShapeVoxels = u64{1} << 27; // per-voxel operations: primitive, line, flood fill
constexpr u64 kMaxReadVoxels = u64{1} << 20;  // get_voxels
constexpr u64 kMaxListVoxels = 100'000;
constexpr i32 kMaxPictureSide = 512; // ascii_slice / projection
constexpr u64 kMaxComponentVoxels = u64{1} << 24;

// Characters of palette indices in pictures (in ascending index order of the colours present).
constexpr std::string_view kColorChars = "123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
constexpr std::string_view kDepthChars = "0123456789abcdefghijklmnopqrstuvwxyz";

const char* kNoModel = "no open model: call model.new (or model.open) first";

// ---- parameter parsing ----

bool parse_i32(yyjson_val* v, i32 lo, i32 hi, i32* out) {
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

bool vec3_from(yyjson_val* v, IVec3* out) {
    if (!v || !yyjson_is_arr(v) || yyjson_arr_size(v) < 3) {
        return false;
    }
    constexpr i32 kLo = -model::kModelCoordLimit, kHi = model::kModelCoordLimit - 1;
    return parse_i32(yyjson_arr_get(v, 0), kLo, kHi, &out->x) &&
           parse_i32(yyjson_arr_get(v, 1), kLo, kHi, &out->y) &&
           parse_i32(yyjson_arr_get(v, 2), kLo, kHi, &out->z);
}

bool get_vec3(yyjson_val* p, const char* key, IVec3* out, std::string* error, bool required = true) {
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
bool get_box(yyjson_val* p, IBox* out, std::string* error, bool required, bool* given = nullptr) {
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

bool get_axis(yyjson_val* p, const char* key, i32 def, i32* out, std::string* error) {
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

bool get_f32(yyjson_val* p, const char* key, f32 def, f32 lo, f32 hi, f32* out, std::string* error) {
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

Document* get_doc(VfEngine& e, yyjson_val* p, std::string* error) {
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

Part* part_from(Document& d, yyjson_val* v, std::string* error) {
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
Part* get_edit_part(Document& d, yyjson_val* p, std::string* error) {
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
Part* get_selection_part(Document& d, std::string* error) {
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

// Queries look at the whole model (visible parts) unless `part` names one; "*" = whole model.
bool get_view_part(Document& d, yyjson_val* p, const Part** out, std::string* error) {
    yyjson_val* v = params::get(p, "part");
    *out = nullptr;
    if (!v || (yyjson_is_str(v) && std::string_view(yyjson_get_str(v)) == "*")) {
        return true;
    }
    *out = part_from(d, v, error);
    return *out != nullptr;
}

// A colour: palette index, palette name, "empty" (0) or "#rrggbb[aa]" (found or appended).
bool color_from(Document& d, yyjson_val* v, const char* what, u16* out, std::string* error) {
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

bool get_color(Document& d, yyjson_val* p, const char* key, u16* out, std::string* error, bool required) {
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
bool get_mode_color(Document& d, yyjson_val* p, EditMode* mode, u16* color, std::string* error) {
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

void write_vec3(JsonWriter& out, IVec3 v) {
    out.begin_array();
    out.i64(v.x);
    out.i64(v.y);
    out.i64(v.z);
    out.end_array();
}

void write_box(JsonWriter& out, const IBox& b) {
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

void write_edit(JsonWriter& out, Document& d, const Part& part, u64 changed) {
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

u64 box_bricks(const IBox& b) {
    const IVec3 b0 = voxel::brick_of(b.min), b1 = voxel::brick_of(b.max);
    return static_cast<u64>(b1.x - b0.x + 1) * static_cast<u64>(b1.y - b0.y + 1) *
           static_cast<u64>(b1.z - b0.z + 1);
}

bool check_volume(const IBox& b, u64 max, const char* what, std::string* error) {
    if (static_cast<u64>(b.volume()) > max) {
        *error = std::format("{}: the box has {} voxels, the limit is {}: split the operation", what,
                             b.volume(), max);
        return false;
    }
    return true;
}

// ---- documents ----

VfResult model_new(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"name", "voxel_size", "palette"}, error))
        return VF_ERR_INVALID_ARG;
    std::string_view name = "untitled", palette = "default";
    f32 voxel_size = 1.0f / 16.0f;
    if (!params::get_str(p, "name", &name, error, false) ||
        !get_f32(p, "voxel_size", voxel_size, 1e-4f, 1e4f, &voxel_size, error) ||
        !params::get_str(p, "palette", &palette, error, false))
        return VF_ERR_INVALID_ARG;
    if (palette != "default" && palette != "empty") {
        *error = "'palette' must be \"default\" (32 named colours) or \"empty\"";
        return VF_ERR_INVALID_ARG;
    }
    Model m = Model::make_default(name);
    m.voxel_size = voxel_size;
    if (palette == "empty") {
        m.palette.resize(1);
    }
    Document& d = e.models.create(std::move(m));
    d.origin_palette = std::string(palette);
    out.begin_object();
    out.key("model");
    out.u64(d.id);
    out.key("part");
    out.u64(d.active_part);
    out.key("palette_size");
    out.u64(d.model.palette.size());
    out.end_object();
    return VF_OK;
}

VfResult model_close(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    const u32 id = d->id;
    const bool dirty = d->dirty;
    e.models.close(id);
    out.begin_object();
    out.key("closed");
    out.u64(id);
    out.key("unsaved_changes");
    out.boolean(dirty);
    out.key("active");
    out.u64(e.models.active_id());
    out.end_object();
    return VF_OK;
}

VfResult model_activate(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model"}, error))
        return VF_ERR_INVALID_ARG;
    if (!params::get(p, "model")) {
        *error = "missing required parameter 'model' (see model.list)";
        return VF_ERR_INVALID_ARG;
    }
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    e.models.activate(d->id);
    out.begin_object();
    out.key("active");
    out.u64(d->id);
    out.end_object();
    return VF_OK;
}

VfResult model_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    out.begin_object();
    out.key("active");
    out.u64(e.models.active_id());
    out.key("models");
    out.begin_array();
    for (const auto& d : e.models.documents()) {
        out.begin_object();
        out.key("id");
        out.u64(d->id);
        out.key("name");
        out.string(d->model.name);
        out.key("parts");
        out.u64(d->model.parts.size());
        out.key("voxels");
        out.u64(d->model.voxel_count());
        out.key("path");
        out.string(d->path);
        out.key("dirty");
        out.boolean(d->dirty);
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

// ---- files ----

// File paths are used as given: relative to the engine's working directory, or absolute.
bool get_path(yyjson_val* p, std::string_view* out, bool required, std::string* error) {
    if (!params::get_str(p, "path", out, error, required))
        return false;
    if (required && out->empty()) {
        *error = "'path' must not be empty";
        return false;
    }
    return true;
}

void write_opened(JsonWriter& out, const Document& d) {
    out.begin_object();
    out.key("model");
    out.u64(d.id);
    out.key("name");
    out.string(d.model.name);
    out.key("part");
    out.u64(d.active_part);
    out.key("parts");
    out.u64(d.model.parts.size());
    out.key("palette_size");
    out.u64(d.model.palette.size());
    out.key("voxels");
    out.u64(d.model.voxel_count());
    out.key("hash");
    out.string(std::format("{:016x}", d.model.hash()));
    out.key("path");
    out.string(d.path);
    out.end_object();
}

VfResult model_save(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "path", "incremental"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    std::string_view path_param;
    bool incremental = false;
    if (!get_path(p, &path_param, false, error) ||
        !params::get_bool(p, "incremental", false, &incremental, error))
        return VF_ERR_INVALID_ARG;
    std::string path = path_param.empty() ? d->path : platform::path_absolute(path_param);
    if (path.empty()) {
        *error = "the model has never been saved: give 'path' (for example \"models/robot.vfmodel.toml\")";
        return VF_ERR_INVALID_ARG;
    }
    if (incremental) { // next free version next to it: robot_001, robot_002, ...
        path = model::next_version_path(path, platform::file_exists);
        if (path.empty()) {
            *error = "incremental save needs a .vfmodel.toml path";
            return VF_ERR_INVALID_ARG;
        }
    }
    usize toml_bytes = 0, bin_bytes = 0;
    if (!model::save_model(d->model, d->active_part, path, &toml_bytes, &bin_bytes, error))
        return model::is_model_path(path) ? VF_ERR_UNKNOWN : VF_ERR_INVALID_ARG;
    d->path = path;
    d->dirty = false;
    out.begin_object();
    out.key("path");
    out.string(path);
    out.key("voxels_path");
    out.string(model::bin_path_for(path));
    out.key("toml_bytes");
    out.u64(toml_bytes);
    out.key("bin_bytes");
    out.u64(bin_bytes);
    out.key("hash");
    out.string(std::format("{:016x}", d->model.hash()));
    out.end_object();
    return VF_OK;
}

VfResult model_open(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"path"}, error))
        return VF_ERR_INVALID_ARG;
    std::string_view path_param;
    if (!get_path(p, &path_param, true, error))
        return VF_ERR_INVALID_ARG;
    const std::string path = platform::path_absolute(path_param);
    Model m;
    u32 active = 0;
    if (!model::load_model(path, &m, &active, error))
        return platform::file_exists(path) ? VF_ERR_VALIDATION : VF_ERR_NOT_FOUND;
    Document& d = e.models.create(std::move(m));
    d.active_part = active;
    d.path = path;
    d.dirty = false;
    d.origin = model::Origin::File;
    write_opened(out, d);
    return VF_OK;
}

// Opens a copy (an autosave) as if it were the original: the document gets the original path (or
// none for a never-saved model) and stays unsaved, so Save writes over the original, not the copy.
VfResult model_recover(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"file", "path"}, error))
        return VF_ERR_INVALID_ARG;
    yyjson_val* file = yyjson_obj_get(p, "file");
    if (!file || !yyjson_is_str(file) || yyjson_get_len(file) == 0) {
        *error = "'file' is required: the copy to recover (a .vfmodel.toml, for example an autosave)";
        return VF_ERR_INVALID_ARG;
    }
    std::string_view original;
    if (!get_path(p, &original, false, error))
        return VF_ERR_INVALID_ARG;
    const std::string copy =
        platform::path_absolute(std::string_view(yyjson_get_str(file), yyjson_get_len(file)));
    Model m;
    u32 active = 0;
    if (!model::load_model(copy, &m, &active, error))
        return platform::file_exists(copy) ? VF_ERR_VALIDATION : VF_ERR_NOT_FOUND;
    Document& d = e.models.create(std::move(m));
    d.active_part = active;
    d.path = original.empty() ? std::string() : platform::path_absolute(original);
    d.dirty = true; // not written to the original yet
    d.origin = model::Origin::File;
    write_opened(out, d);
    return VF_OK;
}

VfResult model_import(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"path", "name"}, error))
        return VF_ERR_INVALID_ARG;
    std::string_view path_param, name;
    if (!get_path(p, &path_param, true, error) || !params::get_str(p, "name", &name, error, false))
        return VF_ERR_INVALID_ARG;
    if (!path_param.ends_with(".vox")) {
        *error = "model.import reads MagicaVoxel .vox files; open .vfmodel.toml files with model.open";
        return VF_ERR_INVALID_ARG;
    }
    const std::string path = platform::path_absolute(path_param);
    Model m;
    if (!model::vox_import_file(path, &m, error))
        return platform::file_exists(path) ? VF_ERR_VALIDATION : VF_ERR_NOT_FOUND;
    if (!name.empty()) {
        m.name = std::string(name);
    }
    Document& d = e.models.create(std::move(m));
    d.dirty = true; // not saved as .vfmodel yet; path stays empty
    d.origin = model::Origin::Import;
    write_opened(out, d);
    return VF_OK;
}

VfResult model_export(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "path"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    std::string_view path_param;
    if (!get_path(p, &path_param, true, error))
        return VF_ERR_INVALID_ARG;
    if (!path_param.ends_with(".vox")) {
        *error = "model.export writes MagicaVoxel .vox files: the path must end with .vox (save .vfmodel "
                 "with model.save)";
        return VF_ERR_INVALID_ARG;
    }
    const std::string path = platform::path_absolute(path_param);
    usize bytes = 0;
    if (!model::vox_export_file(d->model, path, &bytes, error))
        return VF_ERR_VALIDATION;
    u64 shapes = 0;
    for (const Part& part : d->model.parts) {
        shapes += part.volume.count() != 0;
    }
    out.begin_object();
    out.key("path");
    out.string(path);
    out.key("bytes");
    out.u64(bytes);
    out.key("shapes");
    out.u64(shapes);
    out.key("voxels");
    out.u64(d->model.voxel_count());
    out.end_object();
    return VF_OK;
}

// ---- recipes ----

// Commands a recipe may run: edits of its own model and the selection that edits use. File,
// document, history and clipboard commands are not steps (they reach outside the model).
constexpr std::string_view kRecipeCommands[] = {
    "model.palette.set",
    "model.part.add",
    "model.part.remove",
    "model.part.set",
    "model.part.duplicate",
    "model.part.separate",
    "model.part.join",
    "model.part.transform",
    "model.set_voxels",
    "model.fill_box",
    "model.primitive",
    "model.line",
    "model.brush",
    "model.flood_fill",
    "model.paint",
    "model.select",
    "model.selection.delete",
    "model.selection.paint",
    "model.transform_selection",
};
// Steps that depend on the selection: model.recipe.record cannot replay them yet (the selection is
// not in the history, ADR-030).
constexpr std::string_view kSelectionCommands[] = {"model.selection.delete", "model.selection.paint",
                                                   "model.transform_selection", "model.paste",
                                                   "model.part.separate"};

bool recipe_command_allowed(std::string_view name) {
    return std::find(std::begin(kRecipeCommands), std::end(kRecipeCommands), name) !=
           std::end(kRecipeCommands);
}

constexpr usize kMaxRecipeFile = 16u << 20;

VfResult model_recipe_run(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"file", "text", "params", "name"}, error))
        return VF_ERR_INVALID_ARG;
    std::string_view file, text, name;
    if (!params::get_str(p, "file", &file, error, false) ||
        !params::get_str(p, "text", &text, error, false) || !params::get_str(p, "name", &name, error, false))
        return VF_ERR_INVALID_ARG;
    if (file.empty() == text.empty()) {
        *error = "give either 'file' (path to a recipe .toml) or 'text' (the recipe itself)";
        return VF_ERR_INVALID_ARG;
    }
    std::string source = "recipe", content;
    if (!file.empty()) {
        source = platform::path_absolute(file);
        if (!platform::file_read_all(source, &content, kMaxRecipeFile, error))
            return VF_ERR_NOT_FOUND;
        text = content;
    }
    model::Recipe recipe;
    if (!model::recipe_expand(text, source, params::get(p, "params"), &recipe, error))
        return VF_ERR_VALIDATION;
    for (usize i = 0; i < recipe.steps.size(); ++i) {
        const model::RecipeStep& st = recipe.steps[i];
        if (!recipe_command_allowed(st.cmd)) {
            *error =
                std::format("{}:{}: '{}' cannot be a recipe step (allowed: model.palette.set, model.part.*, "
                            "model.set_voxels, fill_box, primitive, line, brush, flood_fill, paint, select, "
                            "selection.delete/paint, transform_selection)",
                            source, st.line, st.cmd);
            return VF_ERR_VALIDATION;
        }
    }

    Model m = Model::make_default(name.empty() ? std::string_view(recipe.name) : name);
    m.voxel_size = recipe.voxel_size;
    if (recipe.palette == "empty") {
        m.palette.resize(1);
    }
    Document& d = e.models.create(std::move(m));
    d.origin_palette = recipe.palette;
    const u32 id = d.id;
    // Every step is an ordinary command (one undo step each, source "recipe"), so the model's
    // history is the recipe and model.recipe.record gives it back.
    const std::string saved_source = e.command_source, saved_name = e.command_name;
    JsonWriter sink;
    VfResult r = VF_OK;
    for (usize i = 0; i < recipe.steps.size() && r == VF_OK; ++i) {
        const model::RecipeStep& st = recipe.steps[i];
        std::string args = std::format("{{\"model\":{}", id);
        args += st.args.size() > 2 ? "," + st.args.substr(1) : "}";
        yyjson_doc* doc = yyjson_read(args.data(), args.size(), 0);
        const CommandEntry* c = e.commands.find(st.cmd);
        if (!doc || !c || !c->native) {
            *error = std::format("internal: step {} cannot be dispatched", i);
            r = VF_ERR_UNKNOWN;
        } else {
            e.command_source = "recipe";
            e.command_name = st.cmd;
            sink = JsonWriter();
            std::string step_error;
            r = c->native(e, yyjson_doc_get_root(doc), sink, &step_error);
            if (r != VF_OK) {
                *error = std::format("{}:{}: step {} ({}): {}", source, st.line, i, st.cmd, step_error);
            }
        }
        yyjson_doc_free(doc);
    }
    e.command_source = saved_source;
    e.command_name = saved_name;
    if (r != VF_OK) {
        e.models.close(id); // nothing half-built stays open
        return r;
    }
    Document* built = e.models.find(id);
    built->dirty = true;
    out.begin_object();
    out.key("model");
    out.u64(id);
    out.key("name");
    out.string(built->model.name);
    out.key("steps");
    out.u64(recipe.steps.size());
    out.key("parts");
    out.u64(built->model.parts.size());
    out.key("voxels");
    out.u64(built->model.voxel_count());
    out.key("hash");
    out.string(std::format("{:016x}", built->model.hash()));
    out.end_object();
    return VF_OK;
}

// Removes the "model" key from a command's params JSON (a recipe addresses its own model).
std::string strip_model_key(const std::string& json) {
    yyjson_doc* doc = yyjson_read(json.data(), json.size(), 0);
    yyjson_mut_doc* mdoc = doc ? yyjson_doc_mut_copy(doc, nullptr) : nullptr;
    yyjson_doc_free(doc);
    if (!mdoc) {
        return "{}";
    }
    yyjson_mut_val* root = yyjson_mut_doc_get_root(mdoc);
    if (yyjson_mut_is_obj(root)) {
        yyjson_mut_obj_remove_key(root, "model");
    }
    usize len = 0;
    char* s = yyjson_mut_write(mdoc, 0, &len);
    std::string result = s ? std::string(s, len) : "{}";
    std::free(s);
    yyjson_mut_doc_free(mdoc);
    return result;
}

VfResult model_recipe_record(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "path", "description"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    std::string_view path, description;
    if (!params::get_str(p, "path", &path, error, false) ||
        !params::get_str(p, "description", &description, error, false))
        return VF_ERR_INVALID_ARG;
    if (!path.empty() && !path.ends_with(".toml")) {
        *error = "'path' must end with .toml (for example \"recipes/chair.recipe.toml\")";
        return VF_ERR_INVALID_ARG;
    }
    if (d->origin != model::Origin::New) {
        *error = std::format("model {} was {}: a recipe replays only the commands made since model.new or "
                             "model.recipe.run, and this model has voxels from a file",
                             d->id,
                             d->origin == model::Origin::File ? "opened from a file" : "imported from .vox");
        return VF_ERR_VALIDATION;
    }
    if (d->history.evicted() > 0) {
        *error =
            std::format("the oldest {} steps of model {} were evicted from the undo history (memory budget): "
                        "the recipe cannot be complete",
                        d->history.evicted(), d->id);
        return VF_ERR_VALIDATION;
    }
    model::Recipe recipe;
    recipe.description = std::string(description);
    recipe.name = d->model.name;
    recipe.voxel_size = d->model.voxel_size;
    recipe.palette = d->origin_palette;
    const auto& steps = d->history.steps();
    for (usize i = 0; i < d->history.position(); ++i) {
        const model::HistoryStep& s = steps[i];
        // A group (editor stroke) is replayed as the commands it was made of.
        std::vector<model::HistoryStep::SubCommand> cmds = s.group;
        if (cmds.empty()) {
            cmds.push_back({s.label, s.args});
        }
        for (const model::HistoryStep::SubCommand& c : cmds) {
            const bool selection = std::find(std::begin(kSelectionCommands), std::end(kSelectionCommands),
                                             c.cmd) != std::end(kSelectionCommands);
            if (selection || !recipe_command_allowed(c.cmd) || c.args.empty()) {
                *error = std::format(
                    "history step {} ({}) cannot be recorded{}: undo it or rebuild without it", i, c.cmd,
                    selection ? " yet: it depends on the selection, which the history does not keep" : "");
                return VF_ERR_VALIDATION;
            }
            recipe.steps.push_back({c.cmd, strip_model_key(c.args), 0});
        }
    }
    const std::string text = model::recipe_to_toml(recipe);
    std::string abs;
    if (!path.empty()) {
        abs = platform::path_absolute(path);
        if (!platform::file_write_atomic(abs, text, error))
            return VF_ERR_UNKNOWN;
    }
    out.begin_object();
    out.key("steps");
    out.u64(recipe.steps.size());
    out.key("hash");
    out.string(std::format("{:016x}", d->model.hash()));
    if (!abs.empty()) {
        out.key("path");
        out.string(abs);
    }
    out.key("bytes");
    out.u64(text.size());
    out.key("recipe");
    out.string(text);
    out.end_object();
    return VF_OK;
}

// ---- palette ----

void write_palette_entry(JsonWriter& out, const Model& m, u32 i) {
    const model::PaletteEntry& c = m.palette[i];
    out.begin_object();
    out.key("index");
    out.u64(i);
    out.key("color");
    out.string(model::format_hex_color(c));
    out.key("name");
    out.string(c.name);
    out.key("material");
    out.string(model::material_name(c.material));
    out.key("roughness");
    out.f64(c.roughness);
    out.key("emission");
    out.f64(c.emission);
    out.end_object();
}

VfResult model_palette_get(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "offset", "limit"}, error))
        return VF_ERR_INVALID_ARG;
    u64 offset = 0, limit = 0;
    if (!params::get_u64(p, "offset", 1, 1, model::kMaxPalette, &offset, error) ||
        !params::get_u64(p, "limit", 256, 1, model::kMaxPalette, &limit, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    const Model& m = d->model;
    out.begin_object();
    out.key("count");
    out.u64(m.palette.size() - 1);
    out.key("entries");
    out.begin_array();
    for (u64 i = offset; i < m.palette.size() && i < offset + limit; ++i) {
        write_palette_entry(out, m, static_cast<u32>(i));
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult model_palette_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "entries"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    yyjson_val* arr = params::get(p, "entries");
    if (!arr || !yyjson_is_arr(arr) || yyjson_arr_size(arr) == 0) {
        *error = "'entries' must be a non-empty array of {index?, color?, name?, material?, roughness?, "
                 "emission?}";
        return VF_ERR_INVALID_ARG;
    }
    // Validate everything on a copy first: a failing entry must not leave half the palette changed.
    std::vector<model::PaletteEntry> palette = d->model.palette;
    std::vector<u32> indices;
    size_t idx, max;
    yyjson_val* v;
    yyjson_arr_foreach(arr, idx, max, v) {
        const std::string where = std::format("entries[{}]", idx);
        if (!yyjson_is_obj(v)) {
            *error = where + " must be an object";
            return VF_ERR_INVALID_ARG;
        }
        std::string e2;
        if (!check_keys(v, {"index", "color", "name", "material", "roughness", "emission"}, &e2)) {
            *error = where + ": " + e2;
            return VF_ERR_INVALID_ARG;
        }
        u64 i = palette.size();
        if (!params::get_u64(v, "index", palette.size(), 1, palette.size(), &i, &e2)) {
            *error =
                std::format("{}: 'index' must be 1..{} (an existing entry, or the next free index to append)",
                            where, palette.size());
            return VF_ERR_INVALID_ARG;
        }
        if (i == palette.size()) {
            if (palette.size() >= model::kMaxPalette) {
                *error = std::format("{}: the palette is full ({} entries)", where, model::kMaxPalette);
                return VF_ERR_INVALID_ARG;
            }
            if (!params::get(v, "color")) {
                *error = where + ": a new entry needs 'color' (\"#rrggbb\")";
                return VF_ERR_INVALID_ARG;
            }
            palette.emplace_back();
        }
        model::PaletteEntry& c = palette[i];
        std::string_view s;
        if (params::get(v, "color")) {
            if (!params::get_str(v, "color", &s, &e2, true) ||
                !model::parse_hex_color(s, &c.r, &c.g, &c.b, &c.a)) {
                *error = where + ": 'color' must be \"#rrggbb\" or \"#rrggbbaa\"";
                return VF_ERR_INVALID_ARG;
            }
        }
        if (params::get(v, "name")) {
            if (!params::get_str(v, "name", &s, &e2, true)) {
                *error = where + ": " + e2;
                return VF_ERR_INVALID_ARG;
            }
            if (s == "empty" || (!s.empty() && s[0] == '#')) {
                *error = std::format("{}: the name '{}' is reserved", where, s);
                return VF_ERR_INVALID_ARG;
            }
            for (u32 j = 1; j < palette.size(); ++j) {
                if (j != i && !s.empty() && palette[j].name == s) {
                    *error = std::format("{}: the name '{}' is already used by entry {}", where, s, j);
                    return VF_ERR_INVALID_ARG;
                }
            }
            c.name = std::string(s);
        }
        if (params::get(v, "material")) {
            if (!params::get_str(v, "material", &s, &e2, true) || !model::parse_material(s, &c.material)) {
                *error = where + ": 'material' must be \"diffuse\", \"metal\", \"emissive\" or \"glass\"";
                return VF_ERR_INVALID_ARG;
            }
        }
        if (!get_f32(v, "roughness", c.roughness, 0.0f, 1.0f, &c.roughness, &e2) ||
            !get_f32(v, "emission", c.emission, 0.0f, 100.0f, &c.emission, &e2)) {
            *error = where + ": " + e2;
            return VF_ERR_INVALID_ARG;
        }
        indices.push_back(static_cast<u32>(i));
    }
    d->model.palette = std::move(palette);
    d->dirty = true;
    out.begin_object();
    out.key("indices");
    out.begin_array();
    for (const u32 i : indices) {
        out.u64(i);
    }
    out.end_array();
    out.key("palette_size");
    out.u64(d->model.palette.size() - 1);
    out.end_object();
    return VF_OK;
}

// ---- parts ----

bool is_descendant(const Model& m, u32 id, u32 ancestor) {
    for (u32 cur = id, guard = 0; cur != 0 && guard <= m.parts.size(); ++guard) {
        if (cur == ancestor) {
            return true;
        }
        const Part* p = m.find_part(cur);
        cur = p ? p->parent : 0;
    }
    return false;
}

bool check_part_name(const Model& m, std::string_view name, const Part* self, std::string* error) {
    if (name.empty() || name == "*") {
        *error = "a part name must be non-empty and not \"*\"";
        return false;
    }
    for (const Part& p : m.parts) {
        if (&p != self && p.name == name) {
            *error = std::format("a part named '{}' already exists (id {})", name, p.id);
            return false;
        }
    }
    return true;
}

void write_part(JsonWriter& out, const Document& d, const Part& p) {
    out.begin_object();
    out.key("id");
    out.u64(p.id);
    out.key("name");
    out.string(p.name);
    out.key("parent");
    out.u64(p.parent);
    out.key("offset");
    write_vec3(out, p.offset);
    out.key("visible");
    out.boolean(p.visible);
    out.key("locked");
    out.boolean(p.locked);
    out.key("active");
    out.boolean(p.id == d.active_part);
    out.key("voxels");
    out.u64(p.volume.count());
    out.key("bounds");
    write_box(out, p.volume.bounds());
    out.end_object();
}

VfResult model_part_add(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "name", "parent", "offset", "active"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    std::string_view name;
    bool active = true;
    IVec3 offset{};
    if (!params::get_str(p, "name", &name, error, true) || !check_part_name(d->model, name, nullptr, error) ||
        !get_vec3(p, "offset", &offset, error, false) || !params::get_bool(p, "active", true, &active, error))
        return VF_ERR_INVALID_ARG;
    u32 parent = 0;
    if (yyjson_val* pv = params::get(p, "parent")) {
        const Part* pp = part_from(*d, pv, error);
        if (!pp)
            return VF_ERR_NOT_FOUND;
        parent = pp->id;
    }
    Part part;
    part.id = d->model.next_part_id++;
    part.name = std::string(name);
    part.parent = parent;
    part.offset = offset;
    d->model.parts.push_back(std::move(part));
    const Part& added = d->model.parts.back();
    if (active) {
        d->active_part = added.id;
    }
    d->dirty = true;
    out.begin_object();
    out.key("part");
    out.u64(added.id);
    out.key("active");
    out.u64(d->active_part);
    out.end_object();
    return VF_OK;
}

// "body" -> "body.001", "body.001" -> "body.002" (Blender naming), the first name not taken.
std::string unique_part_name(const Model& m, std::string_view base) {
    if (base.size() > 4 && base[base.size() - 4] == '.' &&
        std::all_of(base.end() - 3, base.end(), [](char c) { return c >= '0' && c <= '9'; })) {
        base.remove_suffix(4);
    }
    for (u32 n = 1;; ++n) {
        std::string name = std::format("{}.{:03}", base, n);
        if (std::none_of(m.parts.begin(), m.parts.end(), [&](const Part& p) { return p.name == name; })) {
            return name;
        }
    }
}

// A new part after the last one, tracked for undo; returns its id (pointers into parts move).
u32 add_part_like(Document& d, const Part& like, std::string name) {
    Part part;
    part.id = d.model.next_part_id++;
    part.name = std::move(name);
    part.parent = like.parent;
    part.offset = like.offset;
    const u32 id = part.id;
    d.model.parts.push_back(std::move(part));
    if (d.history.recording()) {
        d.history.track(d.model.parts.back());
    }
    return id;
}

void write_new_part(JsonWriter& out, Document& d, u32 id) {
    const Part* p = d.model.find_part(id);
    out.begin_object();
    out.key("part");
    out.u64(id);
    out.key("name");
    out.string(p ? p->name : "");
    out.key("voxels");
    out.u64(p ? p->volume.count() : 0);
    out.key("active");
    out.u64(d.active_part);
    out.end_object();
}

VfResult model_part_duplicate(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "name", "offset"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    yyjson_val* pv = params::get(p, "part");
    Part* src = pv ? part_from(*d, pv, error) : d->model.find_part(d->active_part);
    if (!src) {
        if (!pv) {
            *error = "the model has no active part";
        }
        return VF_ERR_NOT_FOUND;
    }
    std::string_view name;
    IVec3 move{};
    if (!params::get_str(p, "name", &name, error, false) || !get_vec3(p, "offset", &move, error, false))
        return VF_ERR_INVALID_ARG;
    const std::string new_name = name.empty() ? unique_part_name(d->model, src->name) : std::string(name);
    if (!check_part_name(d->model, new_name, nullptr, error))
        return VF_ERR_INVALID_ARG;
    const u32 src_id = src->id;
    const u32 id = add_part_like(*d, *src, new_name);
    src = d->model.find_part(src_id);
    Part* dup = d->model.find_part(id);
    for (const IVec3 b : src->volume.sorted_bricks()) {
        dup->volume.put_brick(b, *src->volume.find_brick(b));
    }
    dup->offset = src->offset + move;
    dup->visible = src->visible;
    d->active_part = id;
    d->dirty = true;
    write_new_part(out, *d, id);
    return VF_OK;
}

VfResult model_part_separate(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "name"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* src = get_selection_part(*d, error);
    std::string_view name;
    if (!src || !params::get_str(p, "name", &name, error, false))
        return VF_ERR_INVALID_ARG;
    const std::string new_name = name.empty() ? unique_part_name(d->model, src->name) : std::string(name);
    if (!check_part_name(d->model, new_name, nullptr, error))
        return VF_ERR_INVALID_ARG;
    const u32 src_id = src->id;
    const u32 id = add_part_like(*d, *src, new_name);
    src = d->model.find_part(src_id);
    Part* sep = d->model.find_part(id);
    model::for_each_selected(d->selection.mask, [&](IVec3 q) {
        const u16 v = src->volume.get(q);
        if (v != 0) {
            sep->volume.set(q, v);
            src->volume.set(q, 0);
        }
    });
    d->selection.part = id; // the selection follows the voxels into the new part
    d->active_part = id;
    d->dirty = true;
    write_new_part(out, *d, id);
    return VF_OK;
}

VfResult model_part_join(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "parts", "into"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    yyjson_val* iv = params::get(p, "into");
    Part* into = iv ? part_from(*d, iv, error) : d->model.find_part(d->active_part);
    if (!into)
        return VF_ERR_NOT_FOUND;
    if (into->locked) {
        *error = std::format("part '{}' is locked", into->name);
        return VF_ERR_INVALID_ARG;
    }
    yyjson_val* arr = params::get(p, "parts");
    if (!arr || !yyjson_is_arr(arr) || yyjson_arr_size(arr) == 0 || yyjson_arr_size(arr) > 4096) {
        *error = "'parts' must be a non-empty array of part ids or names to join into 'into'";
        return VF_ERR_INVALID_ARG;
    }
    std::vector<u32> ids;
    usize i, n;
    yyjson_val* v;
    yyjson_arr_foreach(arr, i, n, v) {
        Part* part = part_from(*d, v, error);
        if (!part)
            return VF_ERR_NOT_FOUND;
        if (part->id == into->id || std::find(ids.begin(), ids.end(), part->id) != ids.end()) {
            continue;
        }
        if (part->locked) {
            *error = std::format("part '{}' is locked", part->name);
            return VF_ERR_INVALID_ARG;
        }
        ids.push_back(part->id);
    }
    // Check the range first: nothing changes if a voxel would not fit.
    const IVec3 io = into->offset;
    for (const u32 id : ids) {
        const Part* part = d->model.find_part(id);
        const IBox b = part->volume.bounds();
        if (b.empty()) {
            continue;
        }
        const IVec3 lo = b.min + part->offset - io, hi = b.max + part->offset - io;
        if (!voxel::in_range(lo) || !voxel::in_range(hi)) {
            *error = std::format("part '{}' is too far from '{}' to join", part->name, into->name);
            return VF_ERR_INVALID_ARG;
        }
    }
    if (d->history.recording()) {
        d->history.track(*into);
    }
    const u32 into_id = into->id;
    u64 moved = 0;
    for (const u32 id : ids) {
        Part* part = d->model.find_part(id);
        Part* dst = d->model.find_part(into_id);
        if (d->history.recording()) {
            d->history.track(*part);
        }
        const IVec3 delta = part->offset - dst->offset;
        part->volume.visit_box(part->volume.bounds(), [&](IVec3 q, u16 val) {
            if (val != 0) {
                dst->volume.set(q + delta, val);
                ++moved;
            }
        });
        for (const IVec3 b : part->volume.sorted_bricks()) {
            part->volume.put_brick(b, voxel::Brick{});
        }
        if (d->selection.part == id) {
            d->selection.clear();
        }
        for (Part& c : d->model.parts) {
            if (c.parent == id) {
                c.parent = into_id;
            }
        }
        std::erase_if(d->model.parts, [&](const Part& x) { return x.id == id; });
    }
    d->active_part = into_id;
    d->dirty = true;
    out.begin_object();
    out.key("part");
    out.u64(into_id);
    out.key("joined");
    out.u64(ids.size());
    out.key("voxels_moved");
    out.u64(moved);
    out.end_object();
    return VF_OK;
}

VfResult model_part_transform(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "axis", "degrees", "scale", "mirror"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    model::VolumeTransform t;
    if (!get_axis(p, "axis", 1, &t.axis, error) || !get_axis(p, "mirror", -1, &t.mirror_axis, error))
        return VF_ERR_INVALID_ARG;
    if (yyjson_val* dv = params::get(p, "degrees")) {
        if (!yyjson_is_num(dv) || std::abs(yyjson_get_num(dv)) > 1e6) {
            *error = "'degrees' must be a number";
            return VF_ERR_INVALID_ARG;
        }
        t.degrees = static_cast<f32>(yyjson_get_num(dv));
    }
    if (yyjson_val* sv = params::get(p, "scale")) {
        if (yyjson_is_num(sv)) {
            t.scale[0] = t.scale[1] = t.scale[2] = static_cast<f32>(yyjson_get_num(sv));
        } else if (yyjson_is_arr(sv) && yyjson_arr_size(sv) == 3 && yyjson_is_num(yyjson_arr_get(sv, 0)) &&
                   yyjson_is_num(yyjson_arr_get(sv, 1)) && yyjson_is_num(yyjson_arr_get(sv, 2))) {
            for (usize k = 0; k < 3; ++k) {
                t.scale[k] = static_cast<f32>(yyjson_get_num(yyjson_arr_get(sv, k)));
            }
        } else {
            *error = "'scale' must be a number or [sx, sy, sz]";
            return VF_ERR_INVALID_ARG;
        }
    }
    voxel::Volume result;
    {
        // Read the part before tracking it: a failed transform must not touch the history.
        yyjson_val* pv = params::get(p, "part");
        const Part* src = pv ? part_from(*d, pv, error) : d->model.find_part(d->active_part);
        if (!src)
            return VF_ERR_NOT_FOUND;
        if (!model::transform_volume(src->volume, t, kMaxBoxBricks, &result, error))
            return VF_ERR_INVALID_ARG;
    }
    Part* part = get_edit_part(*d, p, error);
    if (!part)
        return VF_ERR_INVALID_ARG;
    for (const IVec3 b : part->volume.sorted_bricks()) {
        part->volume.put_brick(b, voxel::Brick{});
    }
    for (const IVec3 b : result.sorted_bricks()) {
        part->volume.put_brick(b, *result.find_brick(b));
    }
    if (d->selection.part == part->id) {
        d->selection.clear(); // the selected positions no longer mean the same voxels
    }
    d->dirty = true;
    out.begin_object();
    out.key("part");
    out.string(part->name);
    out.key("exact");
    out.boolean(model::is_exact(t));
    out.key("voxels");
    out.u64(part->volume.count());
    out.key("bounds");
    write_box(out, part->volume.bounds());
    out.end_object();
    return VF_OK;
}

VfResult model_part_remove(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    yyjson_val* pv = params::get(p, "part");
    if (!pv) {
        *error = "missing required parameter 'part' (id or name)";
        return VF_ERR_INVALID_ARG;
    }
    Part* part = part_from(*d, pv, error);
    if (!part)
        return VF_ERR_NOT_FOUND;
    if (d->model.parts.size() == 1) {
        *error =
            "cannot remove the only part of a model: add another part first or clear it with model.fill_box";
        return VF_ERR_INVALID_ARG;
    }
    const u32 id = part->id, parent = part->parent;
    const u64 voxels = part->volume.count();
    // Erase through the journal first: undo brings the voxels back into the recreated part.
    if (d->history.recording()) {
        d->history.track(*part);
    }
    for (const IVec3 b : part->volume.sorted_bricks()) {
        part->volume.put_brick(b, voxel::Brick{});
    }
    if (d->selection.part == id) {
        d->selection.clear();
    }
    for (Part& c : d->model.parts) {
        if (c.parent == id) {
            c.parent = parent; // children move up to the removed part's parent
        }
    }
    std::erase_if(d->model.parts, [&](const Part& x) { return x.id == id; });
    if (d->active_part == id) {
        d->active_part = d->model.parts.back().id;
    }
    d->dirty = true;
    out.begin_object();
    out.key("removed");
    out.u64(id);
    out.key("voxels");
    out.u64(voxels);
    out.key("active");
    out.u64(d->active_part);
    out.end_object();
    return VF_OK;
}

VfResult model_part_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "name", "parent", "offset", "visible", "locked", "active"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    yyjson_val* pv = params::get(p, "part");
    if (!pv) {
        *error = "missing required parameter 'part' (id or name)";
        return VF_ERR_INVALID_ARG;
    }
    Part* part = part_from(*d, pv, error);
    if (!part)
        return VF_ERR_NOT_FOUND;
    std::string_view name = part->name;
    IVec3 offset = part->offset;
    bool visible = part->visible, locked = part->locked, active = d->active_part == part->id;
    if (!params::get_str(p, "name", &name, error, false) || !check_part_name(d->model, name, part, error) ||
        !get_vec3(p, "offset", &offset, error, false) ||
        !params::get_bool(p, "visible", visible, &visible, error) ||
        !params::get_bool(p, "locked", locked, &locked, error) ||
        !params::get_bool(p, "active", active, &active, error))
        return VF_ERR_INVALID_ARG;
    u32 parent = part->parent;
    if (yyjson_val* parent_v = params::get(p, "parent")) {
        if (yyjson_is_uint(parent_v) && yyjson_get_uint(parent_v) == 0) {
            parent = 0;
        } else {
            const Part* pp = part_from(*d, parent_v, error);
            if (!pp)
                return VF_ERR_NOT_FOUND;
            if (is_descendant(d->model, pp->id, part->id)) {
                *error = std::format("part '{}' cannot be a child of '{}': that would make a cycle",
                                     part->name, pp->name);
                return VF_ERR_INVALID_ARG;
            }
            parent = pp->id;
        }
    }
    if (!active && d->active_part == part->id) {
        *error = "a model always has an active part: activate another part instead of deactivating this one";
        return VF_ERR_INVALID_ARG;
    }
    part->name = std::string(name);
    part->offset = offset;
    part->visible = visible;
    part->locked = locked;
    part->parent = parent;
    if (active) {
        d->active_part = part->id;
    }
    d->dirty = true;
    write_part(out, *d, *part);
    return VF_OK;
}

VfResult model_part_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    out.begin_object();
    out.key("active");
    out.u64(d->active_part);
    out.key("parts");
    out.begin_array();
    for (const Part& part : d->model.parts) {
        write_part(out, *d, part);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

// ---- edits ----

VfResult model_set_voxels(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "voxels", "color"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_edit_part(*d, p, error);
    if (!part)
        return VF_ERR_INVALID_ARG;
    u16 def_color = 0;
    const bool has_color = params::get(p, "color") != nullptr;
    if (!get_color(*d, p, "color", &def_color, error, false))
        return VF_ERR_INVALID_ARG;
    yyjson_val* arr = params::get(p, "voxels");
    if (!arr || !yyjson_is_arr(arr) || yyjson_arr_size(arr) == 0 || yyjson_arr_size(arr) > kMaxSetVoxels) {
        *error = std::format("'voxels' must be an array of 1..{} entries [x, y, z] or [x, y, z, color]",
                             kMaxSetVoxels);
        return VF_ERR_INVALID_ARG;
    }
    // Parse everything first: an invalid entry must not leave a half-applied edit.
    std::vector<IVec3> pos;
    std::vector<u16> val;
    pos.reserve(yyjson_arr_size(arr));
    val.reserve(yyjson_arr_size(arr));
    size_t idx, max;
    yyjson_val* v;
    yyjson_arr_foreach(arr, idx, max, v) {
        IVec3 q;
        const usize n = yyjson_is_arr(v) ? yyjson_arr_size(v) : 0;
        if ((n != 3 && n != 4) || !vec3_from(v, &q)) {
            *error =
                std::format("voxels[{}] must be [x, y, z] or [x, y, z, color] with coordinates in {}..{}",
                            idx, -model::kModelCoordLimit, model::kModelCoordLimit - 1);
            return VF_ERR_INVALID_ARG;
        }
        u16 c = def_color;
        if (n == 4) {
            if (!color_from(*d, yyjson_arr_get(v, 3), std::format("voxels[{}]", idx).c_str(), &c, error))
                return VF_ERR_INVALID_ARG;
        } else if (!has_color) {
            *error =
                std::format("voxels[{}] has no colour: give [x, y, z, color] or a top-level 'color'", idx);
            return VF_ERR_INVALID_ARG;
        }
        pos.push_back(q);
        val.push_back(c);
    }
    u64 changed = 0;
    for (usize i = 0; i < pos.size(); ++i) {
        changed += part->volume.set(pos[i], val[i]) != val[i];
    }
    write_edit(out, *d, *part, changed);
    return VF_OK;
}

VfResult model_fill_box(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "min", "max", "color", "mode"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_edit_part(*d, p, error);
    IBox box;
    EditMode mode;
    u16 color;
    if (!part || !get_box(p, &box, error, true) || !get_mode_color(*d, p, &mode, &color, error))
        return VF_ERR_INVALID_ARG;
    if (box_bricks(box) > kMaxBoxBricks) {
        *error = std::format("fill_box: the box spans {} bricks of 32³, the limit is {}: split the operation",
                             box_bricks(box), kMaxBoxBricks);
        return VF_ERR_INVALID_ARG;
    }
    write_edit(out, *d, *part, model::fill_box(part->volume, box, mode, color));
    return VF_OK;
}

VfResult model_primitive(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "shape", "min", "max", "color", "mode", "axis", "flip", "hollow"},
                    error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_edit_part(*d, p, error);
    model::PrimitiveDesc desc;
    EditMode mode;
    u16 color;
    std::string_view shape;
    u64 hollow = 0;
    if (!part || !params::get_str(p, "shape", &shape, error, true))
        return VF_ERR_INVALID_ARG;
    if (!model::parse_shape(shape, &desc.shape)) {
        *error = "'shape' must be one of: box, ellipsoid, cylinder, cone, pyramid, torus (lines: model.line)";
        return VF_ERR_INVALID_ARG;
    }
    if (!get_box(p, &desc.box, error, true) || !get_mode_color(*d, p, &mode, &color, error) ||
        !get_axis(p, "axis", 1, &desc.axis, error) ||
        !params::get_bool(p, "flip", false, &desc.flip, error) ||
        !params::get_u64(p, "hollow", 0, 0, 1024, &hollow, error) ||
        !check_volume(desc.box, kMaxShapeVoxels, "primitive", error))
        return VF_ERR_INVALID_ARG;
    desc.hollow = static_cast<i32>(hollow);
    u64 changed = 0;
    if (!model::draw_primitive(part->volume, desc, mode, color, &changed, error))
        return VF_ERR_INVALID_ARG;
    write_edit(out, *d, *part, changed);
    return VF_OK;
}

VfResult model_line(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "from", "to", "radius", "color", "mode"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_edit_part(*d, p, error);
    IVec3 a, b;
    f32 radius = 0;
    EditMode mode;
    u16 color;
    if (!part || !get_vec3(p, "from", &a, error) || !get_vec3(p, "to", &b, error) ||
        !get_f32(p, "radius", 0.0f, 0.0f, 256.0f, &radius, error) ||
        !get_mode_color(*d, p, &mode, &color, error))
        return VF_ERR_INVALID_ARG;
    const i32 r = static_cast<i32>(std::ceil(radius));
    if (!check_volume({min3(a, b) - IVec3{r, r, r}, max3(a, b) + IVec3{r, r, r}}, kMaxShapeVoxels, "line",
                      error))
        return VF_ERR_INVALID_ARG;
    write_edit(out, *d, *part, model::draw_line(part->volume, a, b, radius, mode, color));
    return VF_OK;
}

VfResult model_brush(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "points", "radius", "shape", "color", "mode"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_edit_part(*d, p, error);
    if (!part)
        return VF_ERR_INVALID_ARG;
    yyjson_val* pts = params::get(p, "points");
    constexpr usize kMaxPoints = 4096;
    if (!pts || !yyjson_is_arr(pts) || yyjson_arr_size(pts) == 0 || yyjson_arr_size(pts) > kMaxPoints) {
        *error =
            std::format("'points' must be an array of 1..{} [x, y, z] (one point = one stamp)", kMaxPoints);
        return VF_ERR_INVALID_ARG;
    }
    std::vector<IVec3> points;
    points.reserve(yyjson_arr_size(pts));
    usize idx = 0, max = 0;
    yyjson_val* it = nullptr;
    yyjson_arr_foreach(pts, idx, max, it) {
        IVec3 v;
        if (!vec3_from(it, &v) || yyjson_arr_size(it) != 3) {
            *error = std::format("points[{}] must be [x, y, z] with integers in ±{}", idx,
                                 model::kModelCoordLimit);
            return VF_ERR_INVALID_ARG;
        }
        points.push_back(v);
    }
    f32 radius = 1.0f;
    std::string_view shape_name = "sphere";
    EditMode mode;
    u16 color;
    if (!get_f32(p, "radius", 1.0f, 0.0f, 64.0f, &radius, error) ||
        !params::get_str(p, "shape", &shape_name, error, false) ||
        !get_mode_color(*d, p, &mode, &color, error))
        return VF_ERR_INVALID_ARG;
    model::BrushShape shape;
    if (shape_name == "sphere") {
        shape = model::BrushShape::Sphere;
    } else if (shape_name == "cube") {
        shape = model::BrushShape::Cube;
    } else {
        *error = "'shape' must be \"sphere\" or \"cube\"";
        return VF_ERR_INVALID_ARG;
    }
    // Every segment is bounded by its own box: the sum of their volumes bounds the work.
    const i32 r = static_cast<i32>(std::ceil(radius));
    u64 work = 0;
    for (usize i = 0; i < points.size(); ++i) {
        const IVec3 a = points[i == 0 ? 0 : i - 1], b = points[i];
        work += static_cast<u64>(IBox{min3(a, b) - IVec3{r, r, r}, max3(a, b) + IVec3{r, r, r}}.volume());
    }
    if (work > kMaxShapeVoxels) {
        *error = std::format("brush: the stroke covers {} voxels, the limit is {}: split it", work,
                             kMaxShapeVoxels);
        return VF_ERR_INVALID_ARG;
    }
    write_edit(out, *d, *part,
               model::brush_stroke(part->volume, points.data(), points.size(), radius, shape, mode, color));
    return VF_OK;
}

VfResult model_flood_fill(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "start", "color", "plane", "min", "max"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_edit_part(*d, p, error);
    IVec3 start;
    u16 color = 0;
    i32 plane = -1;
    IBox limit;
    bool limit_given = false;
    if (!part || !get_vec3(p, "start", &start, error) || !get_color(*d, p, "color", &color, error, true) ||
        !get_axis(p, "plane", -1, &plane, error) || !get_box(p, &limit, error, false, &limit_given))
        return VF_ERR_INVALID_ARG;
    if (!limit_given) {
        // Default limit: the part's bounds and the start voxel, grown by one voxel so that filling
        // empty space reaches around the model but stays finite.
        limit = part->volume.bounds();
        limit.extend(start);
        limit = IBox{limit.min - IVec3{1, 1, 1}, limit.max + IVec3{1, 1, 1}};
    } else if (!limit.contains(start)) {
        *error = "'start' must lie inside the box min..max";
        return VF_ERR_INVALID_ARG;
    }
    if (!check_volume(limit, kMaxShapeVoxels, "flood_fill", error))
        return VF_ERR_INVALID_ARG;
    write_edit(out, *d, *part, model::flood_fill(part->volume, start, color, limit, plane));
    return VF_OK;
}

VfResult model_paint(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "color", "from", "min", "max"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_edit_part(*d, p, error);
    u16 color = 0, from = 0;
    IBox box;
    bool box_given = false;
    if (!part || !get_color(*d, p, "color", &color, error, true) ||
        !get_color(*d, p, "from", &from, error, false) || !get_box(p, &box, error, false, &box_given))
        return VF_ERR_INVALID_ARG;
    if (!box_given) {
        box = part->volume.bounds();
    }
    if (box_bricks(box) > kMaxBoxBricks) {
        *error = "paint: the box is too large: split the operation";
        return VF_ERR_INVALID_ARG;
    }
    write_edit(out, *d, *part, model::replace_color(part->volume, box, from, color));
    return VF_OK;
}

// ---- queries ----

VfResult model_get_voxels(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "min", "max", "format", "limit"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    const Part* only = nullptr;
    IBox box;
    std::string_view format = "list";
    u64 limit = 0;
    if (!get_view_part(*d, p, &only, error) || !get_box(p, &box, error, true) ||
        !params::get_str(p, "format", &format, error, false) ||
        !params::get_u64(p, "limit", 10'000, 1, kMaxListVoxels, &limit, error) ||
        !check_volume(box, kMaxReadVoxels, "get_voxels", error))
        return VF_ERR_INVALID_ARG;
    if (format != "list" && format != "dense") {
        *error = "'format' must be \"list\" (non-empty voxels as [x, y, z, color]) or \"dense\" (all values, "
                 "X then Z then Y)";
        return VF_ERR_INVALID_ARG;
    }
    std::vector<u16> data;
    model::read_region(d->model, only, box, &data);
    out.begin_object();
    out.key("box");
    write_box(out, box);
    if (format == "dense") {
        out.key("order");
        out.string("x fastest, then z, then y");
        out.key("values");
        out.begin_array();
        for (const u16 v : data) {
            out.u64(v);
        }
        out.end_array();
    } else {
        u64 total = 0, written = 0;
        out.key("voxels");
        out.begin_array();
        const IVec3 s = box.size();
        usize i = 0;
        for (i32 y = 0; y < s.y; ++y) {
            for (i32 z = 0; z < s.z; ++z) {
                for (i32 x = 0; x < s.x; ++x, ++i) {
                    if (data[i] == 0) {
                        continue;
                    }
                    ++total;
                    if (written < limit) {
                        ++written;
                        out.begin_array();
                        out.i64(box.min.x + x);
                        out.i64(box.min.y + y);
                        out.i64(box.min.z + z);
                        out.u64(data[i]);
                        out.end_array();
                    }
                }
            }
        }
        out.end_array();
        out.key("total");
        out.u64(total);
        out.key("truncated");
        out.boolean(total > written);
    }
    out.end_object();
    return VF_OK;
}

VfResult model_hash(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    out.begin_object();
    out.key("hash");
    out.string(std::format("{:016x}", d->model.hash())); // string: JSON numbers lose precision above 2^53
    out.key("voxels");
    out.u64(d->model.voxel_count());
    out.end_object();
    return VF_OK;
}

VfResult model_stats(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    const Part* only = nullptr;
    if (!get_view_part(*d, p, &only, error))
        return VF_ERR_INVALID_ARG;
    const Model& m = d->model;
    std::vector<u64> counts(65536, 0), part_counts;
    u64 voxels = 0, bricks = 0, memory = 0;
    IBox bounds = IBox::none();
    for (const Part& part : m.parts) {
        if (only ? &part != only : !part.visible) {
            continue;
        }
        model::color_counts(part.volume, &part_counts);
        for (usize i = 1; i < counts.size(); ++i) {
            counts[i] += part_counts[i];
        }
        voxels += part.volume.count();
        bricks += part.volume.brick_count();
        memory += part.volume.memory_bytes();
        const IBox b = part.volume.bounds();
        if (!b.empty()) {
            bounds.extend(IBox{b.min + part.offset, b.max + part.offset});
        }
    }
    u64 largest = 0;
    const i64 components = model::count_components(m, only, bounds, kMaxComponentVoxels, &largest);
    out.begin_object();
    out.key("name");
    out.string(m.name);
    out.key("voxel_size");
    out.f64(m.voxel_size);
    out.key("voxels");
    out.u64(voxels);
    out.key("bounds");
    write_box(out, bounds);
    out.key("bricks");
    out.u64(bricks);
    out.key("memory_bytes");
    out.u64(memory);
    out.key("palette_size");
    out.u64(m.palette.size() - 1);
    out.key("colors");
    out.begin_array();
    for (u32 i = 1; i < m.palette.size(); ++i) {
        if (counts[i] == 0) {
            continue;
        }
        out.begin_object();
        out.key("index");
        out.u64(i);
        out.key("name");
        out.string(m.palette[i].name);
        out.key("color");
        out.string(model::format_hex_color(m.palette[i]));
        out.key("count");
        out.u64(counts[i]);
        out.end_object();
    }
    out.end_array();
    out.key("parts");
    out.u64(only ? 1 : m.parts.size());
    out.key("components");
    if (components < 0) {
        out.null();
    } else {
        out.i64(components);
    }
    out.key("largest_component");
    out.u64(largest);
    out.end_object();
    return VF_OK;
}

// Characters for the colours present in a picture: ascending palette index → kColorChars.
struct Legend {
    std::vector<u16> indices; // sorted
    bool overflow = false;

    explicit Legend(const std::vector<u16>& colors) {
        std::vector<u64> seen(65536 / 64, 0);
        for (const u16 c : colors) {
            if (c != 0) {
                seen[c >> 6] |= u64{1} << (c & 63);
            }
        }
        for (u32 w = 0; w < seen.size(); ++w) {
            for (u64 bits = seen[w]; bits != 0; bits &= bits - 1) {
                indices.push_back(static_cast<u16>(w * 64 + static_cast<u32>(std::countr_zero(bits))));
            }
        }
        overflow = indices.size() > kColorChars.size();
    }
    char glyph(u16 c) const {
        if (c == 0) {
            return '.';
        }
        const usize i =
            static_cast<usize>(std::lower_bound(indices.begin(), indices.end(), c) - indices.begin());
        return i < kColorChars.size() ? kColorChars[i] : '?';
    }
    void write(JsonWriter& out, const Model& m) const {
        out.begin_array();
        for (usize i = 0; i < indices.size() && i < kColorChars.size(); ++i) {
            const u16 c = indices[i];
            out.begin_object();
            out.key("char");
            out.string(std::string_view(&kColorChars[i], 1));
            out.key("index");
            out.u64(c);
            out.key("name");
            out.string(c < m.palette.size() ? m.palette[c].name : "");
            out.key("color");
            out.string(c < m.palette.size() ? model::format_hex_color(m.palette[c]) : "");
            out.end_object();
        }
        out.end_array();
    }
};

void write_rows(JsonWriter& out, const model::Picture& pic, const Legend& legend) {
    out.begin_array();
    std::string row;
    for (i32 r = 0; r < pic.height; ++r) {
        row.clear();
        for (i32 c = 0; c < pic.width; ++c) {
            row += legend.glyph(pic.color[static_cast<usize>(r) * pic.width + c]);
        }
        out.string(row);
    }
    out.end_array();
}

// Picture region: `min`/`max` or the bounds of what is viewed; checks the picture size.
bool picture_box(Document& d, const Part* only, yyjson_val* p, const model::ViewAxes& axes, IBox* box,
                 std::string* error) {
    bool given = false;
    if (!get_box(p, box, error, false, &given)) {
        return false;
    }
    if (!given) {
        if (only) {
            const IBox b = only->volume.bounds();
            *box = b.empty() ? b : IBox{b.min + only->offset, b.max + only->offset};
        } else {
            *box = d.model.bounds();
        }
    }
    const IVec3 s = box->size();
    const i32 w = axes.col_axis == 0 ? s.x : axes.col_axis == 1 ? s.y : s.z;
    const i32 h = axes.row_axis == 0 ? s.x : axes.row_axis == 1 ? s.y : s.z;
    if (w > kMaxPictureSide || h > kMaxPictureSide) {
        *error = std::format(
            "the picture would be {}x{} characters, the limit is {} per side: pass a smaller min/max", w, h,
            kMaxPictureSide);
        return false;
    }
    return true;
}

IVec3 picture_origin(const model::ViewAxes& a, const IBox& box) {
    IVec3 o = box.min;
    const auto pick = [&](i32 axis, i32 dir) {
        const i32 v = dir > 0 ? (axis == 0   ? box.min.x
                                 : axis == 1 ? box.min.y
                                             : box.min.z)
                              : (axis == 0   ? box.max.x
                                 : axis == 1 ? box.max.y
                                             : box.max.z);
        (axis == 0 ? o.x : axis == 1 ? o.y : o.z) = v;
    };
    pick(a.col_axis, a.col_dir);
    pick(a.row_axis, a.row_dir);
    pick(a.depth_axis, a.depth_dir); // the near face: depth is counted from it
    return o;
}

VfResult model_ascii_slice(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "axis", "layer", "min", "max"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    const Part* only = nullptr;
    i32 axis = 1, layer = 0;
    if (!get_view_part(*d, p, &only, error) || !get_axis(p, "axis", 1, &axis, error))
        return VF_ERR_INVALID_ARG;
    yyjson_val* lv = params::get(p, "layer");
    if (!lv || !parse_i32(lv, -model::kModelCoordLimit, model::kModelCoordLimit - 1, &layer)) {
        *error = "missing or invalid 'layer': the coordinate of the slice along 'axis' (integer)";
        return VF_ERR_INVALID_ARG;
    }
    const model::ViewAxes axes = model::slice_axes(axis);
    IBox box;
    if (!picture_box(*d, only, p, axes, &box, error))
        return VF_ERR_INVALID_ARG;
    model::Picture pic;
    if (!box.empty()) {
        model::slice_picture(d->model, only, axis, layer, box, &pic);
    }
    const Legend legend(pic.color);
    u64 voxels = 0;
    for (const u16 c : pic.color) {
        voxels += c != 0;
    }
    out.begin_object();
    out.key("axis");
    out.string(axis == 0 ? "x" : axis == 1 ? "y" : "z");
    out.key("layer");
    out.i64(layer);
    out.key("orientation");
    out.string(model::describe_axes(axes));
    out.key("origin");
    write_vec3(out, box.empty() ? IVec3{} : picture_origin(axes, pic.box));
    out.key("width");
    out.i64(pic.width);
    out.key("height");
    out.i64(pic.height);
    out.key("voxels");
    out.u64(voxels);
    out.key("rows");
    write_rows(out, pic, legend);
    out.key("legend");
    legend.write(out, d->model);
    out.key("legend_overflow");
    out.boolean(legend.overflow);
    out.end_object();
    return VF_OK;
}

VfResult model_projection(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "view", "min", "max"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    const Part* only = nullptr;
    std::string_view view = "front";
    model::ViewAxes axes{};
    if (!get_view_part(*d, p, &only, error) || !params::get_str(p, "view", &view, error, false))
        return VF_ERR_INVALID_ARG;
    if (!model::parse_view(view, &axes)) {
        *error = "'view' must be front, back, left, right, top or bottom";
        return VF_ERR_INVALID_ARG;
    }
    IBox box;
    if (!picture_box(*d, only, p, axes, &box, error))
        return VF_ERR_INVALID_ARG;
    model::Picture pic;
    if (!box.empty()) {
        model::projection_picture(d->model, only, axes, box, &pic);
    }
    const Legend legend(pic.color);
    out.begin_object();
    out.key("view");
    out.string(view);
    out.key("orientation");
    out.string(model::describe_axes(axes));
    out.key("origin");
    write_vec3(out, box.empty() ? IVec3{} : picture_origin(axes, box));
    out.key("width");
    out.i64(pic.width);
    out.key("height");
    out.i64(pic.height);
    out.key("rows");
    write_rows(out, pic, legend);
    out.key("depth");
    out.begin_array();
    std::string row;
    for (i32 r = 0; r < pic.height; ++r) {
        row.clear();
        for (i32 c = 0; c < pic.width; ++c) {
            const i32 dep = pic.depth[static_cast<usize>(r) * pic.width + c];
            row += dep < 0 ? '.' : dep < static_cast<i32>(kDepthChars.size()) ? kDepthChars[dep] : '+';
        }
        out.string(row);
    }
    out.end_array();
    out.key("depth_note");
    out.string("voxels from the near face of the box: 0-9, a-z (10-35), + (more); . = nothing");
    out.key("legend");
    legend.write(out, d->model);
    out.key("legend_overflow");
    out.boolean(legend.overflow);
    out.end_object();
    return VF_OK;
}

// ---- history ----

void after_history_move(Document& d) {
    d.dirty = true;
    if (d.selection.part != 0 && !d.model.find_part(d.selection.part)) {
        d.selection.clear();
    }
}

VfResult history_move(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error, bool redo) {
    if (!check_keys(p, {"model", "steps"}, error))
        return VF_ERR_INVALID_ARG;
    u64 steps = 1;
    if (!params::get_u64(p, "steps", 1, 1, 1'000'000, &steps, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    if (d->history.group_open()) {
        *error = "a group of edits is open: call model.history.end_group first";
        return VF_ERR_WRONG_PHASE;
    }
    u64 done = 0;
    while (done < steps && (redo ? d->history.redo(*d) : d->history.undo(*d))) {
        ++done;
    }
    if (done > 0) {
        after_history_move(*d);
    }
    out.begin_object();
    out.key(redo ? "redone" : "undone");
    out.u64(done);
    out.key("position");
    out.u64(d->history.position());
    out.key("steps");
    out.u64(d->history.steps().size());
    out.end_object();
    return VF_OK;
}

VfResult model_undo(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    return history_move(e, p, out, error, false);
}

VfResult model_redo(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    return history_move(e, p, out, error, true);
}

// Edits between begin_group and end_group become one undo step (an editor brush stroke).
VfResult model_history_begin_group(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "label"}, error))
        return VF_ERR_INVALID_ARG;
    std::string_view label = "group";
    if (!params::get_str(p, "label", &label, error, false))
        return VF_ERR_INVALID_ARG;
    if (label.empty() || label.size() > 64) {
        *error = "'label' must be 1..64 characters";
        return VF_ERR_INVALID_ARG;
    }
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    if (d->history.recording()) {
        *error = "a group is already open: call model.history.end_group first";
        return VF_ERR_WRONG_PHASE;
    }
    d->history.begin_group(*d, label, e.command_source);
    out.begin_object();
    out.key("model");
    out.u64(d->id);
    out.end_object();
    return VF_OK;
}

VfResult model_history_end_group(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    if (!d->history.group_open()) {
        *error = "no group is open: call model.history.begin_group first";
        return VF_ERR_WRONG_PHASE;
    }
    const bool added = d->history.end(*d);
    if (added) {
        d->dirty = true;
    }
    out.begin_object();
    out.key("step");
    out.boolean(added); // false: the group changed nothing
    out.key("position");
    out.u64(d->history.position());
    out.end_object();
    return VF_OK;
}

VfResult model_history(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "limit"}, error))
        return VF_ERR_INVALID_ARG;
    u64 limit = 50;
    if (!params::get_u64(p, "limit", 50, 1, 10'000, &limit, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    const model::History& h = d->history;
    out.begin_object();
    out.key("position");
    out.u64(h.position());
    out.key("count");
    out.u64(h.steps().size());
    out.key("bytes");
    out.u64(h.bytes());
    out.key("budget_bytes");
    out.u64(h.budget());
    out.key("evicted");
    out.u64(h.evicted());
    out.key("steps");
    out.begin_array();
    const usize n = h.steps().size();
    for (usize i = n > limit ? n - limit : 0; i < n; ++i) {
        const model::HistoryStep& s = h.steps()[i];
        out.begin_object();
        out.key("index");
        out.u64(i);
        out.key("label");
        out.string(s.label);
        out.key("source");
        out.string(s.source);
        out.key("bricks");
        out.u64(s.bricks());
        out.key("meta");
        out.boolean(s.has_meta);
        out.key("bytes");
        out.u64(s.bytes);
        out.key("applied");
        out.boolean(i < h.position());
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

// ---- selection ----

void write_selection(JsonWriter& out, const Document& d, bool with_colors) {
    const model::Selection& s = d.selection;
    const Part* part = s.part ? d.model.find_part(s.part) : nullptr;
    out.begin_object();
    out.key("part");
    out.string(part ? part->name : "");
    out.key("count");
    out.u64(s.count());
    out.key("bounds");
    write_box(out, s.mask.bounds());
    if (with_colors && part) {
        std::vector<u64> counts(65536, 0);
        model::for_each_selected(s.mask, [&](IVec3 q) { ++counts[part->volume.get(q)]; });
        out.key("colors");
        out.begin_array();
        for (u32 i = 1; i < counts.size(); ++i) {
            if (counts[i] == 0) {
                continue;
            }
            out.begin_object();
            out.key("index");
            out.u64(i);
            out.key("name");
            out.string(i < d.model.palette.size() ? d.model.palette[i].name : "");
            out.key("count");
            out.u64(counts[i]);
            out.end_object();
        }
        out.end_array();
    }
    out.end_object();
}

VfResult model_select(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p,
                    {"model", "part", "by", "mode", "min", "max", "color", "start", "same_color", "normal",
                     "rect", "lasso"},
                    error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    std::string_view by, mode_s = "replace";
    model::SelectMode mode;
    if (!params::get_str(p, "by", &by, error, true) || !params::get_str(p, "mode", &mode_s, error, false))
        return VF_ERR_INVALID_ARG;
    if (!model::parse_select_mode(mode_s, &mode)) {
        *error = "'mode' must be replace, add, subtract or intersect";
        return VF_ERR_INVALID_ARG;
    }
    yyjson_val* pv = params::get(p, "part");
    Part* part = pv ? part_from(*d, pv, error) : d->model.find_part(d->active_part);
    if (!part) {
        if (!pv) {
            *error = "the model has no active part";
        }
        return VF_ERR_NOT_FOUND;
    }
    voxel::Volume cand;
    if (by == "none") {
        d->selection.clear();
    } else if (by == "all") {
        model::candidates_all(*part, &cand);
        model::combine(&d->selection, part->id, cand, mode);
    } else if (by == "invert") {
        model::candidates_invert(*part, d->selection, &cand);
        model::combine(&d->selection, part->id, cand, model::SelectMode::Replace);
    } else if (by == "box" || by == "color") {
        IBox box;
        bool given = false;
        u16 color = 0;
        if (!get_box(p, &box, error, by == "box", &given) ||
            !get_color(*d, p, "color", &color, error, by == "color"))
            return VF_ERR_INVALID_ARG;
        if (!given) {
            box = part->volume.bounds();
        }
        if (box_bricks(box) > kMaxBoxBricks) {
            *error = "select: the box is too large";
            return VF_ERR_INVALID_ARG;
        }
        model::candidates_box(*part, box, color, &cand);
        model::combine(&d->selection, part->id, cand, mode);
    } else if (by == "wand") {
        IVec3 start;
        bool same = true;
        if (!get_vec3(p, "start", &start, error) || !params::get_bool(p, "same_color", true, &same, error))
            return VF_ERR_INVALID_ARG;
        if (part->volume.get(start) == 0) {
            *error = "wand: the start voxel is empty: start on a voxel of the region to select";
            return VF_ERR_INVALID_ARG;
        }
        model::candidates_wand(*part, start, same, &cand);
        model::combine(&d->selection, part->id, cand, mode);
    } else if (by == "face") {
        IVec3 start, normal;
        bool same = false;
        if (!get_vec3(p, "start", &start, error) || !get_vec3(p, "normal", &normal, error) ||
            !params::get_bool(p, "same_color", false, &same, error))
            return VF_ERR_INVALID_ARG;
        if (std::abs(normal.x) + std::abs(normal.y) + std::abs(normal.z) != 1) {
            *error = "face: 'normal' must be a unit axis vector such as [0, 1, 0]";
            return VF_ERR_INVALID_ARG;
        }
        if (part->volume.get(start) == 0 || part->volume.get(start + normal) != 0) {
            *error = "face: 'start' must be a voxel whose neighbour in direction 'normal' is empty";
            return VF_ERR_INVALID_ARG;
        }
        model::candidates_face(*part, start, normal, same, &cand);
        model::combine(&d->selection, part->id, cand, mode);
    } else if (by == "grow" || by == "shrink") {
        if (by == "grow") {
            model::candidates_grow(*part, d->selection, &cand);
        } else {
            model::candidates_shrink(*part, d->selection, &cand);
        }
        model::combine(&d->selection, part->id, cand, model::SelectMode::Replace);
    } else if (by == "rect" || by == "lasso") {
        // Pixels of the 3D view with the current camera (view.camera): voxels whose centre projects
        // inside, at any depth.
        u32 w = 0, h = 0;
        viewport_size(e, &w, &h);
        const ViewProjector proj = viewport_projector(e, w, h);
        std::vector<f32> pts; // x, y pairs
        yyjson_val* arr = params::get(p, by == "rect" ? "rect" : "lasso");
        bool ok = arr && yyjson_is_arr(arr);
        if (ok && by == "rect") {
            ok = yyjson_arr_size(arr) == 4;
            for (usize i = 0; ok && i < 4; ++i) {
                yyjson_val* v = yyjson_arr_get(arr, i);
                ok = yyjson_is_num(v);
                pts.push_back(ok ? static_cast<f32>(yyjson_get_num(v)) : 0.0f);
            }
        } else if (ok) {
            ok = yyjson_arr_size(arr) >= 3 && yyjson_arr_size(arr) <= 4096;
            usize i, n;
            yyjson_val* pt;
            yyjson_arr_foreach(arr, i, n, pt) {
                if (!ok || !yyjson_is_arr(pt) || yyjson_arr_size(pt) != 2 ||
                    !yyjson_is_num(yyjson_arr_get(pt, 0)) || !yyjson_is_num(yyjson_arr_get(pt, 1))) {
                    ok = false;
                    break;
                }
                pts.push_back(static_cast<f32>(yyjson_get_num(yyjson_arr_get(pt, 0))));
                pts.push_back(static_cast<f32>(yyjson_get_num(yyjson_arr_get(pt, 1))));
            }
        }
        if (!ok) {
            *error = by == "rect" ? "rect: give 'rect' as [x0, y0, x1, y1] in view pixels"
                                  : "lasso: give 'lasso' as 3..4096 points [[x, y], ...] in view pixels";
            return VF_ERR_INVALID_ARG;
        }
        const IVec3 off = part->offset;
        auto centre = [&](IVec3 q, f32* x, f32* y) {
            return proj.project({static_cast<f32>(q.x + off.x) + 0.5f, static_cast<f32>(q.y + off.y) + 0.5f,
                                 static_cast<f32>(q.z + off.z) + 0.5f},
                                x, y);
        };
        if (by == "rect") {
            const f32 x0 = std::min(pts[0], pts[2]), x1 = std::max(pts[0], pts[2]);
            const f32 y0 = std::min(pts[1], pts[3]), y1 = std::max(pts[1], pts[3]);
            model::candidates_where(
                *part,
                [&](IVec3 q) {
                    f32 x, y;
                    return centre(q, &x, &y) && x >= x0 && x <= x1 && y >= y0 && y <= y1;
                },
                &cand);
        } else {
            const usize n = pts.size() / 2;
            model::candidates_where(
                *part,
                [&](IVec3 q) {
                    f32 x, y;
                    if (!centre(q, &x, &y)) {
                        return false;
                    }
                    bool in = false; // even-odd rule
                    for (usize i = 0, j = n - 1; i < n; j = i++) {
                        const f32 xi = pts[2 * i], yi = pts[2 * i + 1], xj = pts[2 * j], yj = pts[2 * j + 1];
                        if ((yi > y) != (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi) {
                            in = !in;
                        }
                    }
                    return in;
                },
                &cand);
        }
        model::combine(&d->selection, part->id, cand, mode);
    } else {
        *error = "'by' must be box, color, wand, face, rect, lasso, all, invert, grow, shrink or none";
        return VF_ERR_INVALID_ARG;
    }
    write_selection(out, *d, false);
    return VF_OK;
}

VfResult model_selection(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    write_selection(out, *d, true);
    return VF_OK;
}

VfResult model_selection_delete(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_selection_part(*d, error);
    if (!part)
        return VF_ERR_INVALID_ARG;
    const u64 n = model::delete_selected(*part, d->selection);
    d->selection.mask.clear(); // deleted voxels are no longer selectable
    write_edit(out, *d, *part, n);
    return VF_OK;
}

VfResult model_selection_paint(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "color"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_selection_part(*d, error);
    u16 color = 0;
    if (!part || !get_color(*d, p, "color", &color, error, true))
        return VF_ERR_INVALID_ARG;
    if (color == 0) {
        *error = "paint with a colour; to erase the selection use model.selection.delete";
        return VF_ERR_INVALID_ARG;
    }
    write_edit(out, *d, *part, model::paint_selected(*part, d->selection, color));
    return VF_OK;
}

VfResult model_transform_selection(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "move", "rotate", "turns", "mirror", "copy"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = nullptr;
    model::SelTransform t;
    u64 turns = 1;
    if (!get_vec3(p, "move", &t.move, error, false) || !get_axis(p, "rotate", -1, &t.rotate_axis, error) ||
        !get_axis(p, "mirror", -1, &t.mirror_axis, error) ||
        !params::get_bool(p, "copy", false, &t.copy, error))
        return VF_ERR_INVALID_ARG;
    if (yyjson_val* tv = params::get(p, "turns")) {
        i32 tt = 0;
        if (!parse_i32(tv, -3, 3, &tt) || tt == 0) {
            *error = "'turns' must be ±1..3 quarter turns (right-hand rule around 'rotate')";
            return VF_ERR_INVALID_ARG;
        }
        if (t.rotate_axis < 0) {
            *error = "'turns' needs 'rotate' (the axis: x, y or z)";
            return VF_ERR_INVALID_ARG;
        }
        t.turns = tt;
    } else {
        t.turns = static_cast<i32>(turns);
    }
    part = get_selection_part(*d, error);
    if (!part)
        return VF_ERR_INVALID_ARG;
    u64 changed = 0;
    if (!model::transform_selected(*part, &d->selection, t, &changed, error))
        return VF_ERR_INVALID_ARG;
    write_edit(out, *d, *part, changed);
    return VF_OK;
}

VfResult model_copy(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    const Part* part = d->model.find_part(d->selection.part);
    if (!part || d->selection.count() == 0) {
        *error = "nothing is selected: use model.select first";
        return VF_ERR_INVALID_ARG;
    }
    model::copy_selected(d->model, *part, d->selection, &e.models.clipboard);
    const model::Clipboard& c = e.models.clipboard;
    out.begin_object();
    out.key("voxels");
    out.u64(c.pos.size());
    out.key("colors");
    out.u64(c.colors.size());
    out.key("origin");
    write_vec3(out, c.origin);
    out.end_object();
    return VF_OK;
}

VfResult model_paste(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "at"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    if (e.models.clipboard.empty()) {
        *error = "the clipboard is empty: select voxels and call model.copy first";
        return VF_ERR_INVALID_ARG;
    }
    Part* part = get_edit_part(*d, p, error);
    if (!part)
        return VF_ERR_INVALID_ARG;
    IVec3 at = e.models.clipboard.origin - part->offset; // default: where it was copied from
    if (!get_vec3(p, "at", &at, error, false))
        return VF_ERR_INVALID_ARG;
    u64 changed = 0;
    if (!model::paste(d->model, *part, e.models.clipboard, at, &d->selection, &changed, error))
        return VF_ERR_INVALID_ARG;
    write_edit(out, *d, *part, changed);
    return VF_OK;
}

constexpr u32 kModelEdit = VF_CMD_FLAG_AI_EXPOSED;
constexpr const char* kNoParams = R"({"type":"object","properties":{},"additionalProperties":false})";

// Shared JSON Schema fragments.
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

} // namespace

void register_model_commands(VfEngine& e) {
    const NativeCommandDesc list[] = {
        {"model.new", CmdKind::Command, kModelEdit,
         "Creates a voxel model with one empty part \"body\" and makes it active. Y is up, the model "
         "faces +Z; a "
         "voxel is a palette index (0 = empty).",
         R"j({"type":"object","properties":{"name":{"type":"string","default":"untitled"},"voxel_size":{"type":"number","default":0.0625,"description":"metres per voxel"},"palette":{"type":"string","enum":["default","empty"],"default":"default","description":"default: 32 named colours (red, skin, wood...)"}},"additionalProperties":false})j",
         model_new},
        {"model.close", CmdKind::Command, kModelEdit,
         "Closes a model (unsaved changes are lost; the result says if there were any).",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "},\"additionalProperties\":false}", model_close},
        {"model.activate", CmdKind::Command, kModelEdit,
         "Makes a model the default target of model.* commands.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL
         "},\"required\":[\"model\"],\"additionalProperties\":false}",
         model_activate},
        {"model.list", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Open models with parts, voxel counts, path and dirty flag.", kNoParams, model_list},
        {"model.save", CmdKind::Command, kModelEdit,
         "Saves a model as <name>.vfmodel.toml (meta, palette, parts: readable text) plus "
         "<name>.vfmodel.bin "
         "(voxels, zstd) next to it. Without 'path' saves where it was opened or last saved. Equal "
         "models give "
         "byte-identical files. Paths are relative to the engine's working directory or absolute. "
         "incremental: true saves the next free version instead (robot_001, robot_002, ...).",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL
         ",\"path\":{\"type\":\"string\",\"description\":\"ends with "
         ".vfmodel.toml\"},\"incremental\":{\"type\":\"boolean\",\"default\":false,\"description\":"
         "\"save as the next free version next to the path; the model then refers to it\"}},"
         "\"additionalProperties\":false}",
         model_save},
        {"model.recover", CmdKind::Command, kModelEdit,
         "Opens a copy of a model (for example an editor autosave after a crash) as a new unsaved "
         "model that refers to the original path, so model.save writes over the original. 'path' "
         "empty or absent: the model had never been saved.",
         R"j({"type":"object","properties":{"file":{"type":"string","description":"the copy, ends with .vfmodel.toml"},"path":{"type":"string","description":"original .vfmodel.toml path; empty for a never-saved model"}},"required":["file"],"additionalProperties":false})j",
         model_recover},
        {"model.open", CmdKind::Command, kModelEdit,
         "Opens a .vfmodel.toml (and its .vfmodel.bin) as a new model and makes it active. Errors "
         "name the file, "
         "line and what to fix. The result has model.hash for checking a save/open round trip.",
         R"j({"type":"object","properties":{"path":{"type":"string","description":"ends with .vfmodel.toml"}},"required":["path"],"additionalProperties":false})j",
         model_open},
        {"model.import", CmdKind::Command, kModelEdit,
         "Imports a MagicaVoxel .vox as a new model: every shape of the scene becomes a part (name "
         "from the "
         "scene, translations and rotations applied), palette indices 1..255 and materials kept. "
         ".vox is Z-up: "
         "engine (x, y, z) = vox (x, z, -y).",
         R"j({"type":"object","properties":{"path":{"type":"string","description":"ends with .vox"},"name":{"type":"string","description":"model name (default: the file name)"}},"required":["path"],"additionalProperties":false})j",
         model_import},
        {"model.export", CmdKind::Command, kModelEdit,
         "Exports a model to MagicaVoxel .vox: one shape per non-empty part at its place. Fails if "
         "the model uses "
         "more than 255 colours or a part exceeds 256 voxels along an axis. Lost: palette names, "
         "part parents "
         "and locks.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL
         ",\"path\":{\"type\":\"string\",\"description\":\"ends with "
         ".vox\"}},\"required\":[\"path\"],\"additionalProperties\":false}",
         model_export},
        {"model.recipe.run", CmdKind::Command, kModelEdit,
         "Builds a new model from a recipe: TOML with [model] (name, voxel_size, palette), [params] and "
         "[[step]] cmd/args/repeat. In args \"$p\" is a parameter, \"=expr\" a number computed from "
         "parameters (+ - * / // % min max abs floor ceil round sqrt), \"{expr}\" inside strings is "
         "replaced (\"leg_{i}\"); repeat = n runs a step n times with i = 0..n-1. Every step is one "
         "undo step. On an error nothing stays open and the error names the line.",
         R"j({"type":"object","properties":{"file":{"type":"string","description":"recipe .toml (relative to the engine's working directory)"},"text":{"type":"string","description":"the recipe itself instead of a file"},"params":{"type":"object","description":"overrides of [params]"},"name":{"type":"string","description":"model name (default: [model] name)"}},"additionalProperties":false})j",
         model_recipe_run},
        {"model.recipe.record", CmdKind::Command, kModelEdit,
         "Turns a model's undo history into a recipe (TOML, plain values): model.recipe.run of it gives the "
         "same model.hash. Works for models made by model.new or model.recipe.run; selection operations "
         "cannot be recorded yet.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL
         ",\"path\":{\"type\":\"string\",\"description\":\"also write the recipe here "
         "(.toml)\"},\"description\":{\"type\":\"string\"}},\"additionalProperties\":false}",
         model_recipe_record},
        {"model.palette.get", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Palette entries (index, colour, name, material) from `offset`.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL
         ",\"offset\":{\"type\":\"integer\",\"minimum\":1,\"default\":1},\"limit\":{\"type\":"
         "\"integer\",\"minimum\":1,\"default\":256}},\"additionalProperties\":false}",
         model_palette_get},
        {"model.palette.set", CmdKind::Command, kModelEdit,
         "Changes palette entries or appends new ones (no index, or index = size + 1). All entries "
         "are validated "
         "before any is applied.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL
         ",\"entries\":{\"type\":\"array\",\"minItems\":1,\"items\":{\"type\":\"object\","
         "\"properties\":{\"index\":{\"type\":\"integer\",\"minimum\":1},\"color\":{\"type\":"
         "\"string\",\"description\":\"#rrggbb or "
         "#rrggbbaa\"},\"name\":{\"type\":\"string\"},\"material\":{\"type\":\"string\",\"enum\":["
         "\"diffuse\",\"metal\",\"emissive\",\"glass\"]},\"roughness\":{\"type\":\"number\","
         "\"minimum\":0,\"maximum\":1},\"emission\":{\"type\":\"number\",\"minimum\":0}},"
         "\"additionalProperties\":false}}},\"required\":[\"entries\"],\"additionalProperties\":"
         "false}",
         recorded<model_palette_set>},
        {"model.part.add", CmdKind::Command, kModelEdit,
         "Adds an empty part (like a Blender object) and by default makes it the active part.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL
         ",\"name\":{\"type\":\"string\"},\"parent\":{\"type\":[\"integer\",\"string\"]}," VF_M_VEC3(
             "offset", "translation in voxels") ",\"active\":{\"type\":\"boolean\",\"default\":true}},"
                                                "\"required\":[\"name\"],\"additionalProperties\":false}",
         recorded<model_part_add>},
        {"model.part.remove", CmdKind::Command, kModelEdit,
         "Removes a part with its voxels; its children move to its parent. The last part cannot be "
         "removed.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL
         ",\"part\":{\"type\":[\"integer\",\"string\"]}},\"required\":[\"part\"],"
         "\"additionalProperties\":false}",
         recorded<model_part_remove>},
        {"model.part.duplicate", CmdKind::Command, kModelEdit,
         "Copies a part (default: the active part) with its voxels into a new part, moved by `offset`; "
         "the copy becomes active. Name defaults to the next free \"<name>.001\".",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL
         ",\"part\":{\"type\":[\"integer\",\"string\"]},\"name\":{\"type\":\"string\"}," VF_M_VEC3(
             "offset", "move the copy by [x, y, z] voxels") "},\"additionalProperties\":false}",
         recorded<model_part_duplicate>},
        {"model.part.separate", CmdKind::Command, kModelEdit,
         "Moves the selected voxels out of their part into a new part at the same place (Blender P); "
         "the new part becomes active and keeps the selection.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL
         ",\"name\":{\"type\":\"string\"}},\"additionalProperties\":false}",
         recorded<model_part_separate>},
        {"model.part.join", CmdKind::Command, kModelEdit,
         "Merges `parts` into `into` (default: the active part) keeping every voxel where it is in the "
         "model, then removes them (Blender Ctrl+J); voxels of later parts win where they overlap.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL
         ",\"parts\":{\"type\":\"array\",\"items\":{\"type\":[\"integer\",\"string\"]},\"minItems\":1},"
         "\"into\":{\"type\":[\"integer\",\"string\"]}},\"required\":[\"parts\"],\"additionalProperties\":"
         "false}",
         recorded<model_part_join>},
        {"model.part.transform", CmdKind::Command, kModelEdit,
         "Bakes a transform into a part's voxels around the centre of its bounds: mirror, then scale, "
         "then rotate by `degrees` around `axis` (right-hand rule). Quarter turns and mirrors at scale 1 "
         "are exact; other angles and scales resample with the nearest voxel (`exact` in the result).",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT
         ",\"axis\":{\"type\":\"string\",\"enum\":[\"x\",\"y\",\"z\"],\"default\":\"y\"},"
         "\"degrees\":{\"type\":\"number\",\"default\":0},"
         "\"scale\":{\"type\":[\"number\",\"array\"],\"items\":{\"type\":\"number\"},\"description\":"
         "\"factor "
         "or [sx, sy, sz], 1/64..64\"},"
         "\"mirror\":{\"type\":\"string\",\"enum\":[\"x\",\"y\",\"z\"]}},\"additionalProperties\":false}",
         recorded<model_part_transform>},
        {"model.part.set", CmdKind::Command, kModelEdit,
         "Changes a part: name, parent (0 = root), offset, visible, locked (locked parts refuse "
         "edits), active.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL
         ",\"part\":{\"type\":[\"integer\",\"string\"]},\"name\":{\"type\":\"string\"},\"parent\":{"
         "\"type\":[\"integer\",\"string\"]}," VF_M_VEC3(
             "offset",
             "translation in voxels") ",\"visible\":{\"type\":\"boolean\"},\"locked\":{\"type\":"
                                      "\"boolean\"},\"active\":{\"type\":\"boolean\"}},\"required\":["
                                      "\"part\"],\"additionalProperties\":false}",
         recorded<model_part_set>},
        {"model.part.list", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Parts with flags, offsets, voxel counts and bounds.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "},\"additionalProperties\":false}",
         model_part_list},
        {"model.set_voxels", CmdKind::Command, kModelEdit,
         "Sets single voxels: [x, y, z, color] or [x, y, z] with the top-level colour (colour 0 / "
         "\"empty\" erases). "
         "Batch: up to 1 000 000 per call.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT
         ",\"voxels\":{\"type\":\"array\",\"items\":{\"type\":\"array\"},\"minItems\":1}," VF_M_COLOR(
             "color") "},\"required\":[\"voxels\"],\"additionalProperties\":false}",
         recorded<model_set_voxels>},
        {"model.fill_box", CmdKind::Command, kModelEdit,
         "Fills the box min..max (inclusive corners, any order) in the part: add, remove or paint.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT
         "," VF_M_VEC3("min", "corner") "," VF_M_VEC3("max", "opposite corner (inclusive)") "," VF_M_COLOR(
             "color") "," VF_M_MODE "},\"required\":[\"min\",\"max\"]"
                      ",\"additionalProperties\":"
                      "false}",
         recorded<model_fill_box>},
        {"model.primitive", CmdKind::Command, kModelEdit,
         "Draws a shape inscribed in the box min..max: box, ellipsoid, cylinder, cone, pyramid, "
         "torus (axis for "
         "cylinder/cone/pyramid/torus; flip puts the apex at the low end; hollow = shell thickness).",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT
         ",\"shape\":{\"type\":\"string\",\"enum\":[\"box\",\"ellipsoid\",\"cylinder\",\"cone\","
         "\"pyramid\",\"torus\"]}," VF_M_VEC3("min", "corner") "," VF_M_VEC3(
             "max", "opposite corner (inclusive)") "," VF_M_COLOR("color") "," VF_M_MODE
                                                                           "," VF_M_AXIS(
                                                                               "axis",
                                                                               "y") ",\"flip\":{\"type\":"
                                                                                    "\"boolean\","
                                                                                    "\"default\":false},"
                                                                                    "\"hollow\":{\"type\":"
                                                                                    "\"integer\","
                                                                                    "\"minimum\":0,"
                                                                                    "\"default\":0}},"
                                                                                    "\"required\":["
                                                                                    "\"shape\",\"min\","
                                                                                    "\"max\"],"
                                                                                    "\"additionalProperties"
                                                                                    "\":false}",
         recorded<model_primitive>},
        {"model.line", CmdKind::Command, kModelEdit,
         "Draws a line from..to: radius 0 is a connected one-voxel line, radius > 0 a capsule.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT
         "," VF_M_VEC3("from", "start voxel") "," VF_M_VEC3(
             "to", "end voxel") ",\"radius\":{\"type\":\"number\",\"minimum\":0,\"default\":0}"
                                "," VF_M_COLOR("color") "," VF_M_MODE "},\"required\":[\"from\",\"to\"],"
                                                        "\"additionalProperties\":false}",
         recorded<model_line>},
        {"model.brush", CmdKind::Command, kModelEdit,
         "Brush stroke through points (pencil, eraser, paint brush): a sphere swept along the segments, "
         "or a cube of half-size floor(radius) stamped at every voxel step. One point = one stamp.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT
         ",\"points\":{\"type\":\"array\",\"minItems\":1,\"maxItems\":4096,\"items\":{\"type\":\"array\","
         "\"items\":{\"type\":\"integer\"},\"minItems\":3,\"maxItems\":3},\"description\":\"stroke points "
         "[x, y, z]\"}"
         ",\"radius\":{\"type\":\"number\",\"minimum\":0,\"maximum\":64,\"default\":1}"
         ",\"shape\":{\"type\":\"string\",\"enum\":[\"sphere\",\"cube\"],\"default\":\"sphere\"}"
         "," VF_M_COLOR("color") "," VF_M_MODE "},\"required\":[\"points\"],\"additionalProperties\":false}",
         recorded<model_brush>},
        {"model.flood_fill", CmdKind::Command, kModelEdit,
         "Replaces the 6-connected region of voxels equal to the start voxel by `color` (empty "
         "regions too). Limited "
         "to min..max, by default the part's bounds grown by one voxel; `plane` keeps the fill in "
         "one layer.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT
         "," VF_M_VEC3("start", "seed voxel") "," VF_M_COLOR(
             "color") ",\"plane\":{\"type\":"
                      "\"string\",\"enum\":[\"x\","
                      "\"y\",\"z\"],\"description\":"
                      "\"2D fill in the layer of "
                      "start\"}," VF_M_VEC3("min", "l"
                                                   "i"
                                                   "m"
                                                   "i"
                                                   "t"
                                                   " "
                                                   "c"
                                                   "o"
                                                   "r"
                                                   "n"
                                                   "e"
                                                   "r") "," VF_M_VEC3("max", "limit corner") "},"
                                                                                             "\"required"
                                                                                             "\":["
                                                                                             "\"start\","
                                                                                             "\"color\"]"
                                                                                             ",\"additio"
                                                                                             "nalPropert"
                                                                                             "ies\":"
                                                                                             "false}",
         recorded<model_flood_fill>},
        {"model.paint", CmdKind::Command, kModelEdit,
         "Recolours non-empty voxels of the part (only those of colour `from`, if given) inside "
         "min..max (default: "
         "the whole part).",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT
         "," VF_M_COLOR("color") "," VF_M_COLOR("from") "," VF_M_VEC3("min", "corner") "," VF_M_VEC3(
             "max", "corner") "},\"required\":[\"color\"],\"additionalProperties\":false}",
         recorded<model_paint>},
        {"model.get_voxels", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Voxels of the box min..max (up to 2^20): list of non-empty [x, y, z, color] or dense "
         "values.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_VIEW
         "," VF_M_VEC3("min", "corner") "," VF_M_VEC3(
             "max", "corner") ",\"format\":{\"type\":\"string\",\"enum\":[\"list\",\"dense\"],"
                              "\"default\":\"list\"},\"limit\":{\"type\":\"integer\",\"minimum\":1,"
                              "\"maximum\":100000,\"default\":10000}},\"required\":[\"min\",\"max\"],"
                              "\"additionalProperties\":false}",
         model_get_voxels},
        {"model.hash", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Deterministic hash of the model (palette, parts, voxels). Equal commands on equal files "
         "give equal hashes.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "},\"additionalProperties\":false}", model_hash},
        {"model.stats", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Size and content: voxel count, bounds, colours used with counts, bricks, memory, "
         "6-connected components "
         "(null if the bounds exceed 2^24 voxels).",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_VIEW
         "},\"additionalProperties\":false}",
         model_stats},
        {"model.ascii_slice", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "One layer of the model as text: a character per voxel ('.' empty, legend maps characters "
         "to colours). Axis "
         "z reads like the front view, x like the right view, y like the top view.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_VIEW "," VF_M_AXIS(
             "axis",
             "y") ",\"layer\":{\"type\":\"integer\",\"description\":\"coordinate "
                  "along axis\"}," VF_M_VEC3(
                      "min", "crop corner (default: model "
                             "bounds)") "," VF_M_VEC3("max", "crop corner") "},\"required\":[\"layer\"],"
                                                                            "\"additionalProperties\":false}",
         model_ascii_slice},
        {"model.projection", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Silhouette of the model from a side as text: the nearest voxel's colour per pixel and its "
         "depth.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_VIEW
         ",\"view\":{\"type\":\"string\",\"enum\":[\"front\",\"back\",\"left\",\"right\",\"top\","
         "\"bottom\"],\"default\":\"front\"}," VF_M_VEC3(
             "min", "crop corner (default: model bounds)") "," VF_M_VEC3("max",
                                                                         "crop corner") "},"
                                                                                        "\"additionalPropert"
                                                                                        "ies\":false}",
         model_projection},
        {"model.undo", CmdKind::Command, kModelEdit,
         "Undoes the last `steps` changes of the model (each editing command is one step).",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL
         ",\"steps\":{\"type\":\"integer\",\"minimum\":1,\"default\":1}},\"additionalProperties\":"
         "false}",
         model_undo},
        {"model.redo", CmdKind::Command, kModelEdit, "Redoes `steps` undone changes (a new edit drops them).",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL
         ",\"steps\":{\"type\":\"integer\",\"minimum\":1,\"default\":1}},\"additionalProperties\":"
         "false}",
         model_redo},
        {"model.history", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Undo history: the newest `limit` steps with command, source, touched bricks and memory; "
         "`position` = "
         "number of applied steps. Old steps are evicted above the memory budget (512 MB).",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL
         ",\"limit\":{\"type\":\"integer\",\"minimum\":1,\"default\":50}},\"additionalProperties\":"
         "false}",
         model_history},
        {"model.history.begin_group", CmdKind::Command, kModelEdit,
         "Opens a group: the editing commands until model.history.end_group become one undo step "
         "labelled `label` (the editor uses it for a brush stroke). model.recipe.record replays the "
         "commands of a group. Undo and redo are refused while a group is open.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL
         ",\"label\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":64,\"default\":\"group\"}},"
         "\"additionalProperties\":false}",
         model_history_begin_group},
        {"model.history.end_group", CmdKind::Command, kModelEdit,
         "Closes the open group into one undo step. `step` = false if the group changed nothing.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "},\"additionalProperties\":false}",
         model_history_end_group},
        {"model.select", CmdKind::Command, kModelEdit,
         // clang-format off
         "Selects non-empty voxels of a part (default: the active part): by box (min..max), color "
         "(optionally within min..max), wand (connected from start; same_color=false: any colour), "
         "face (the flat region of exposed faces at start facing `normal`, like a click on a surface), "
         "rect / lasso (voxels whose centre is inside a rectangle or polygon in view pixels with the "
         "current camera, at any depth), all, invert, grow, shrink (one voxel layer), none. mode: "
         "replace, add, subtract, intersect. The selection is not saved and not undone.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT
         ",\"by\":{\"type\":\"string\",\"enum\":[\"box\",\"color\",\"wand\",\"face\",\"rect\",\"lasso\","
         "\"all\",\"invert\",\"grow\",\"shrink\",\"none\"]},"
         "\"mode\":{\"type\":\"string\",\"enum\":[\"replace\",\"add\",\"subtract\",\"intersect\"],"
         "\"default\":\"replace\"},"
         VF_M_VEC3("min", "corner") "," VF_M_VEC3("max", "corner") "," VF_M_COLOR("color") ","
         VF_M_VEC3("start", "wand or face seed voxel") "," VF_M_VEC3("normal", "face: direction the face looks, e.g. [0, 1, 0]") ","
         "\"same_color\":{\"type\":\"boolean\",\"description\":\"wand: default true; face: default false\"},"
         "\"rect\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"minItems\":4,\"maxItems\":4,"
         "\"description\":\"[x0, y0, x1, y1], view pixels\"},"
         "\"lasso\":{\"type\":\"array\",\"items\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},"
         "\"minItems\":2,\"maxItems\":2},\"minItems\":3,\"maxItems\":4096,\"description\":\"polygon [[x, y], ...], view pixels\"}},"
         "\"required\":[\"by\"],\"additionalProperties\":false}",
         // clang-format on
         model_select},
        {"model.selection", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "The current selection (made by a person in the editor or by model.select): part, voxel "
         "count, bounds, "
         "colours.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "},\"additionalProperties\":false}",
         model_selection},
        {"model.selection.delete", CmdKind::Command, kModelEdit, "Erases the selected voxels.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "},\"additionalProperties\":false}",
         recorded<model_selection_delete>},
        {"model.selection.paint", CmdKind::Command, kModelEdit, "Recolours the selected voxels.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL
         "," VF_M_COLOR("color") "},\"required\":[\"color\"],\"additionalProperties\":false}",
         recorded<model_selection_paint>},
        {"model.transform_selection", CmdKind::Command, kModelEdit,
         "Moves the selected voxels: mirror along an axis, rotate by quarter turns (right-hand rule) "
         "around the "
         "selection centre, then move by an offset; copy=true keeps the originals. The selection "
         "follows.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_VEC3(
             "move", "offset in voxels") ",\"rotate\":{\"type\":\"string\",\"enum\":[\"x\",\"y\",\"z\"]},"
                                         "\"turns\":{\"type\":\"integer\",\"minimum\":-3,\"maximum\":3,"
                                         "\"default\":1},\"mirror\":{\"type\":\"string\",\"enum\":[\"x\","
                                         "\"y\",\"z\"]},\"copy\":{\"type\":\"boolean\",\"default\":false}},"
                                         "\"additionalProperties\":false}",
         recorded<model_transform_selection>},
        {"model.copy", CmdKind::Command, kModelEdit,
         "Copies the selected voxels with their colours to the clipboard (shared by all open "
         "models).",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "},\"additionalProperties\":false}", model_copy},
        {"model.paste", CmdKind::Command, kModelEdit,
         "Pastes the clipboard into a part at `at` (default: where it was copied from), maps colours "
         "to the "
         "palette and selects the pasted voxels.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT "," VF_M_VEC3(
             "at", "position of the clipboard's min corner, part-local") "},\"additionalProperties\":"
                                                                         "false}",
         recorded<model_paste>},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
