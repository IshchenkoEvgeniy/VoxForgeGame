// Block models of boxes with textures: box.* (phase 3 E6b, ADR-052).
// docs/architecture/11-voxel-editor.md, "Формы блоков и текстуры".
#include "app/boxes.h"
#include "app/engine.h"
#include "app/viewport.h"
#include "command/commands.h"
#include "command/model_common.h"
#include "command/params.h"
#include "platform/platform.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <set>
#include <yyjson.h>

namespace vf {
namespace {

using namespace blocks;
using params::check_keys;

constexpr usize kMaxFile = 32u << 20;
constexpr usize kMaxPoints = 65536;

std::string text_of(yyjson_val* v) {
    if (yyjson_is_str(v)) {
        return {yyjson_get_str(v), yyjson_get_len(v)};
    }
    if (yyjson_is_bool(v)) {
        return yyjson_get_bool(v) ? "true" : "false";
    }
    return yyjson_is_uint(v) ? std::to_string(yyjson_get_uint(v)) : std::string();
}

void write_numbers(JsonWriter& out, std::span<const f32> v) {
    out.begin_array();
    for (const f32 x : v) {
        out.f64(std::round(static_cast<f64>(x) * 10000) / 10000);
    }
    out.end_array();
}

bool numbers(yyjson_val* v, const char* what, std::span<f32> out, std::string* error) {
    bool ok = yyjson_is_arr(v) && yyjson_arr_size(v) == out.size();
    for (usize i = 0; ok && i < out.size(); ++i) {
        yyjson_val* n = yyjson_arr_get(v, i);
        ok = yyjson_is_num(n) && std::isfinite(yyjson_get_num(n));
        out[i] = ok ? static_cast<f32>(yyjson_get_num(n)) : 0.0f;
    }
    if (!ok) {
        *error = std::format("'{}' must be an array of {} numbers", what, out.size());
    }
    return ok;
}

bool get_open(VfEngine& e, std::string* error) {
    if (!e.boxes.open) {
        *error = "no box model is open: call box.new or box.open first";
    }
    return e.boxes.open;
}

bool may_replace(VfEngine& e, yyjson_val* p, std::string* error) {
    bool discard = false;
    if (!params::get_bool(p, "discard", false, &discard, error)) {
        return false;
    }
    if (e.boxes.open && e.boxes.dirty && !discard) {
        *error = "the box model has unsaved changes: call box.save, or pass discard = true";
        return false;
    }
    return true;
}

void write_face(JsonWriter& out, const BoxElement& e, u8 d) {
    const BoxFace& f = e.faces[d];
    if (!f.on) {
        out.null();
        return;
    }
    f32 uv[4];
    face_uv(e, d, uv);
    out.begin_object();
    out.key("texture");
    out.string(f.texture);
    out.key("uv");
    write_numbers(out, uv);
    out.key("auto_uv");
    out.boolean(!f.has_uv);
    if (f.rotation != 0) {
        out.key("rotation");
        out.i64(f.rotation);
    }
    if (f.cull) {
        out.key("cull");
        out.boolean(true);
    }
    out.end_object();
}

void write_model(VfEngine& e, JsonWriter& out, const std::vector<std::string>* warnings = nullptr) {
    const BoxRuntime& b = e.boxes;
    out.begin_object();
    out.key("name");
    out.string(b.model.name);
    out.key("path");
    out.string(b.path);
    out.key("unsaved_changes");
    out.boolean(b.dirty);
    out.key("model");
    out.u64(b.doc);
    out.key("undo");
    out.u64(b.undo.size());
    out.key("redo");
    out.u64(b.redo.size());
    out.key("textures");
    out.begin_array();
    for (const BoxTexture& t : b.model.textures) {
        out.begin_object();
        out.key("slot");
        out.string(t.slot);
        out.key("size");
        out.begin_array();
        out.i64(t.image ? t.image->width : 0);
        out.i64(t.image ? t.image->height : 0);
        out.end_array();
        out.key("path");
        out.string(t.path);
        out.key("unsaved_changes");
        out.boolean(t.dirty);
        out.end_object();
    }
    out.end_array();
    out.key("elements");
    out.begin_array();
    for (usize i = 0; i < b.model.elements.size(); ++i) {
        const BoxElement& x = b.model.elements[i];
        out.begin_object();
        out.key("index");
        out.u64(i);
        out.key("name");
        out.string(x.name);
        out.key("from");
        write_numbers(out, x.from);
        out.key("to");
        write_numbers(out, x.to);
        if (x.angles != model::Vec3{}) {
            out.key("angles");
            write_numbers(out, x.angles);
            out.key("origin");
            write_numbers(out, x.origin);
        }
        out.key("faces");
        out.begin_object();
        for (u8 d = 0; d < 6; ++d) {
            out.key(kDirName[d]);
            write_face(out, x, d);
        }
        out.end_object();
        if (!x.when.empty()) {
            out.key("when");
            out.begin_object();
            for (const Condition& c : x.when) {
                out.key(c.property);
                out.begin_array();
                for (const std::string& v : c.values) {
                    out.string(v);
                }
                out.end_array();
            }
            out.end_object();
        }
        if (x.wind > 0) {
            out.key("wind");
            out.f64(static_cast<f64>(x.wind));
        }
        if (x.solid) {
            out.key("solid");
            out.boolean(true);
        }
        out.end_object();
    }
    out.end_array();
    if (warnings) {
        out.key("warnings");
        out.begin_array();
        for (const std::string& w : *warnings) {
            out.string(w);
        }
        out.end_array();
    }
    out.end_object();
}

void open_model(VfEngine& e, BoxModel m, std::string path, bool dirty) {
    BoxRuntime& b = e.boxes;
    b.model = std::move(m);
    b.path = std::move(path);
    b.dirty = dirty;
    b.open = true;
    b.state.clear();
    b.undo.clear();
    b.redo.clear();
    sync_boxes(e, true);
    viewport_frame_model(e);
}

VfResult box_new(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view name = "untitled";
    f32 size[2] = {16, 16};
    if (!check_keys(p, {"name", "texture_size", "discard"}, error) ||
        !params::get_str(p, "name", &name, error, false) ||
        (params::get(p, "texture_size") &&
         !numbers(params::get(p, "texture_size"), "texture_size", size, error)))
        return VF_ERR_INVALID_ARG;
    BoxModel m;
    m.name = name;
    for (usize i = 0; i < 2; ++i) {
        m.texture_size[i] = static_cast<i32>(std::clamp(size[i], 0.0f, 1e6f));
    }
    if (!validate(m, error))
        return VF_ERR_INVALID_ARG;
    if (!may_replace(e, p, error))
        return VF_ERR_VALIDATION;
    open_model(e, std::move(m), {}, false);
    write_model(e, out);
    return VF_OK;
}

VfResult box_open(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view given;
    if (!check_keys(p, {"path", "discard"}, error) || !params::get_str(p, "path", &given, error, true))
        return VF_ERR_INVALID_ARG;
    if (!may_replace(e, p, error))
        return VF_ERR_VALIDATION;
    const std::string path = platform::path_absolute(given);
    const bool import = path.ends_with(".bbmodel") || path.ends_with(".json");
    if (!import && !path.ends_with(".toml")) {
        *error = "a box model is *.toml (chapter 08), *.bbmodel (Blockbench) or *.json (Java block model)";
        return VF_ERR_INVALID_ARG;
    }
    std::string text;
    if (!platform::file_read_all(path, &text, kMaxFile, error)) {
        *error = std::format("{}: {}", path, *error);
        return VF_ERR_NOT_FOUND;
    }
    BoxModel m;
    std::vector<std::string> warnings;
    if (!(import ? import_blockbench(text, path, &m, &warnings, error)
                 : parse_box_model(text, path, &m, &warnings, error)))
        return VF_ERR_VALIDATION;
    open_model(e, std::move(m), import ? std::string() : path, import);
    write_model(e, out, &warnings);
    return VF_OK;
}

VfResult box_save(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view given;
    if (!check_keys(p, {"path"}, error) || !params::get_str(p, "path", &given, error, false))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    const std::string path = given.empty() ? e.boxes.path : platform::path_absolute(given);
    if (!path.ends_with(".toml") || path.ends_with(".vfmodel.toml")) {
        *error =
            path.empty() ? "the model has no file yet: give 'path'" : "a box model is saved as <name>.toml";
        return VF_ERR_INVALID_ARG;
    }
    std::vector<std::string> written;
    if (!save_boxes(e.boxes, path, &written, error))
        return VF_ERR_VALIDATION;
    out.begin_object();
    out.key("path");
    out.string(path);
    out.key("written");
    out.begin_array();
    for (const std::string& f : written) {
        out.string(f);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult box_info(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    write_model(e, out);
    return VF_OK;
}

// ---- elements ----

bool face_from(yyjson_val* v, const std::string& what, BoxFace* f, std::string* error) {
    if (yyjson_is_null(v)) {
        f->on = false;
        return true;
    }
    if (!yyjson_is_obj(v)) {
        *error = std::format("{} must be an object, or null: no such face", what);
        return false;
    }
    if (!check_keys(v, {"texture", "uv", "rotation", "cull"}, error)) {
        return false;
    }
    f->on = true;
    std::string_view texture = f->texture;
    if (!params::get_str(v, "texture", &texture, error, false) ||
        !params::get_bool(v, "cull", f->cull, &f->cull, error)) {
        return false;
    }
    f->texture = std::string(texture.starts_with('#') ? texture.substr(1) : texture);
    if (yyjson_val* uv = params::get(v, "uv")) {
        f->has_uv = !yyjson_is_null(uv); // null: by position again
        if (f->has_uv && !numbers(uv, "uv", f->uv, error)) {
            return false;
        }
    }
    if (yyjson_val* r = params::get(v, "rotation"); r && !modelcmd::parse_i32(r, 0, 270, &f->rotation)) {
        *error = "'rotation' of a face is 0, 90, 180 or 270";
        return false;
    }
    return true;
}

// Fields that are given change, the others stay.
bool element_from(yyjson_val* v, BoxElement* x, std::string* error) {
    if (!yyjson_is_obj(v) ||
        !check_keys(v, {"index", "name", "from", "to", "angles", "origin", "faces", "when", "wind"}, error)) {
        *error = error->empty() ? "an element is an object with from and to" : *error;
        return false;
    }
    std::string_view name = x->name;
    if (!params::get_str(v, "name", &name, error, false) ||
        !modelcmd::get_f32(v, "wind", x->wind, 0, 1, &x->wind, error)) {
        return false;
    }
    x->name = std::string(name.substr(0, 64));
    for (const auto& [key, dst] : {std::pair{"from", &x->from}, std::pair{"to", &x->to},
                                   std::pair{"angles", &x->angles}, std::pair{"origin", &x->origin}}) {
        if (yyjson_val* n = params::get(v, key); n && !numbers(n, key, *dst, error)) {
            return false;
        }
    }
    if (yyjson_val* faces = params::get(v, "faces")) {
        if (!yyjson_is_obj(faces) ||
            !check_keys(faces, {"all", "north", "east", "south", "west", "up", "down"}, error)) {
            *error = error->empty() ? "'faces' is { all: {...}, up: {...}, down: null }" : *error;
            return false;
        }
        for (u8 d = 0; d < 6; ++d) {
            for (const char* key : {"all", kDirName[d]}) {
                if (yyjson_val* f = params::get(faces, key);
                    f && !face_from(f, std::format("faces.{}", key), &x->faces[d], error)) {
                    return false;
                }
            }
        }
    }
    if (yyjson_val* when = params::get(v, "when")) {
        x->when.clear();
        if (!yyjson_is_obj(when) && !yyjson_is_null(when)) {
            *error = "'when' is { property: value or [values] }";
            return false;
        }
        usize i, n, j, k;
        yyjson_val *key, *val, *one;
        yyjson_obj_foreach(when, i, n, key, val) {
            Condition c;
            c.property = text_of(key);
            if (yyjson_is_arr(val)) {
                yyjson_arr_foreach(val, j, k, one) {
                    c.values.push_back(text_of(one));
                }
            } else {
                c.values.push_back(text_of(val));
            }
            if (std::find(c.values.begin(), c.values.end(), "") != c.values.end()) {
                *error = std::format("'when.{}' needs names, integers or booleans", c.property);
                return false;
            }
            x->when.push_back(std::move(c));
        }
    }
    return true;
}

VfResult apply(VfEngine& e, BoxModel next, JsonWriter& out, std::string* error, const char* drag = "",
               bool more = false) {
    if (!validate(next, error))
        return VF_ERR_INVALID_ARG;
    push_box_edit(e.boxes, std::exchange(e.boxes.model, std::move(next)), drag, more);
    sync_boxes(e, false);
    write_model(e, out);
    return VF_OK;
}

VfResult edit_elements(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error, bool add) {
    bool more = false;
    if (!(add ? check_keys(p, {"elements"}, error) : check_keys(p, {"elements", "continue"}, error)) ||
        !params::get_bool(p, "continue", false, &more, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    yyjson_val* list = params::get(p, "elements");
    if (!yyjson_is_arr(list) || yyjson_arr_size(list) == 0 || yyjson_arr_size(list) > kMaxBoxElements) {
        *error = "'elements' must be an array of elements";
        return VF_ERR_INVALID_ARG;
    }
    BoxModel next = e.boxes.model;
    usize i, n;
    yyjson_val* v;
    yyjson_arr_foreach(list, i, n, v) {
        std::string why;
        yyjson_val* index = yyjson_is_obj(v) ? yyjson_obj_get(v, "index") : nullptr;
        if (add) {
            BoxElement x;
            x.name = std::format("box_{}", next.elements.size());
            if (!next.textures.empty()) {
                for (BoxFace& f : x.faces) {
                    f.texture = next.textures[0].slot;
                }
            }
            if (index) {
                why = "a new element has no index: use box.set to change one";
            }
            next.elements.push_back(std::move(x));
        } else if (!yyjson_is_uint(index) || yyjson_get_uint(index) >= next.elements.size()) {
            why = std::format("'index' must name one of the {} elements", next.elements.size());
        }
        BoxElement* x = !why.empty() ? nullptr
                        : add        ? &next.elements.back()
                                     : &next.elements[yyjson_get_uint(index)];
        if (!x || !element_from(v, x, &why)) {
            *error = std::format("elements[{}]: {}", i, why);
            return VF_ERR_INVALID_ARG;
        }
    }
    return apply(e, std::move(next), out, error, add ? "" : "#set", more);
}
VfResult box_add(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    return edit_elements(e, p, out, error, true);
}
VfResult box_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    return edit_elements(e, p, out, error, false);
}

VfResult box_remove(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"indices"}, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    std::set<u64, std::greater<>> gone; // from the end
    usize i, n;
    yyjson_val* v;
    yyjson_arr_foreach(params::get(p, "indices"), i, n, v) {
        if (!yyjson_is_uint(v) || yyjson_get_uint(v) >= e.boxes.model.elements.size()) {
            *error =
                std::format("indices[{}] is not one of the {} elements", i, e.boxes.model.elements.size());
            return VF_ERR_INVALID_ARG;
        }
        gone.insert(yyjson_get_uint(v));
    }
    if (gone.empty()) {
        *error = "'indices' must be an array of element indices";
        return VF_ERR_INVALID_ARG;
    }
    BoxModel next = e.boxes.model;
    for (const u64 k : gone) {
        next.elements.erase(next.elements.begin() + static_cast<std::ptrdiff_t>(k));
    }
    return apply(e, std::move(next), out, error);
}

// ---- textures ----

bool color_from(yyjson_val* p, const char* key, u32* out, std::string* error) {
    std::string_view s;
    if (!params::get_str(p, key, &s, error, true)) {
        return false;
    }
    u8 r = 0, g = 0, b = 0, a = 255;
    if (s == "none") {
        a = 0;
    } else if (!model::parse_hex_color(s, &r, &g, &b, &a)) {
        *error = std::format("'{}' must be \"#rrggbb\", \"#rrggbbaa\" or \"none\" (see-through)", key);
        return false;
    }
    *out = model::pack_rgba(r, g, b, a);
    return true;
}

BoxTexture* slot_from(VfEngine& e, yyjson_val* p, BoxModel& m, std::string* error) {
    std::string_view slot;
    if (!get_open(e, error) || !params::get_str(p, "slot", &slot, error, true)) {
        return nullptr;
    }
    BoxTexture* t = m.texture(slot);
    if (!t) {
        std::string have;
        for (const BoxTexture& x : m.textures) {
            have += (have.empty() ? "" : ", ") + x.slot;
        }
        *error = std::format("no texture '{}' (there are: {})", slot, have.empty() ? "none" : have);
    }
    return t;
}

VfResult texture_add(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view slot, file;
    f32 size[2];
    if (!check_keys(p, {"slot", "path", "color", "size"}, error) ||
        !params::get_str(p, "slot", &slot, error, true) || !params::get_str(p, "path", &file, error, false))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    BoxModel next = e.boxes.model;
    size[0] = static_cast<f32>(next.texture_size[0]);
    size[1] = static_cast<f32>(next.texture_size[1]);
    BoxTexture t;
    t.slot = slot;
    auto image = std::make_shared<model::Image>();
    if (!file.empty()) {
        if (params::get(p, "color") || params::get(p, "size")) {
            *error = "give either a 'path', or a 'color' and a 'size'";
            return VF_ERR_INVALID_ARG;
        }
        t.path = platform::path_absolute(file);
        if (!model::load_image(t.path, image.get(), error))
            return VF_ERR_NOT_FOUND;
        if (!t.path.ends_with(".png")) { // painted ones are saved as PNG
            t.path.clear();
            t.dirty = true;
        }
    } else {
        u32 color = 0xFFFFFFFF;
        if ((params::get(p, "color") && !color_from(p, "color", &color, error)) ||
            (params::get(p, "size") && !numbers(params::get(p, "size"), "size", size, error)))
            return VF_ERR_INVALID_ARG;
        if (!(size[0] >= 1 && size[1] >= 1 && size[0] <= kMaxTextureSide && size[1] <= kMaxTextureSide)) {
            *error = std::format("'size' is 1..{} pixels", kMaxTextureSide);
            return VF_ERR_INVALID_ARG;
        }
        *image = make_texture(static_cast<i32>(size[0]), static_cast<i32>(size[1]), color);
        t.dirty = true;
    }
    t.image = std::move(image);
    if (BoxTexture* old = next.texture(slot)) {
        if (old->image) {
            *error = std::format("the model already has a texture '{}'", slot);
            return VF_ERR_ALREADY_EXISTS;
        }
        *old = std::move(t); // its file was missing
    } else {
        next.textures.push_back(std::move(t));
    }
    return apply(e, std::move(next), out, error);
}

VfResult texture_remove(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"slot"}, error))
        return VF_ERR_INVALID_ARG;
    BoxModel next = e.boxes.model;
    const BoxTexture* t = slot_from(e, p, next, error);
    if (!t)
        return VF_ERR_NOT_FOUND;
    next.textures.erase(next.textures.begin() + (t - next.textures.data()));
    return apply(e, std::move(next), out, error);
}

VfResult texture_paint(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view tool_name = "pencil";
    u32 color = 0;
    bool more = false;
    PixelTool tool{};
    if (!check_keys(p, {"slot", "tool", "points", "color", "continue"}, error) ||
        !params::get_str(p, "tool", &tool_name, error, false) || !color_from(p, "color", &color, error) ||
        !params::get_bool(p, "continue", false, &more, error))
        return VF_ERR_INVALID_ARG;
    if (!parse_pixel_tool(tool_name, &tool)) {
        *error = "'tool' is pencil, line, rect, fill or replace";
        return VF_ERR_INVALID_ARG;
    }
    std::vector<Pixel> points;
    usize i, n;
    yyjson_val* v;
    yyjson_val* list = params::get(p, "points");
    bool ok = yyjson_is_arr(list) && yyjson_arr_size(list) > 0 && yyjson_arr_size(list) <= kMaxPoints;
    yyjson_arr_foreach(list, i, n, v) {
        Pixel x;
        ok = ok && yyjson_is_arr(v) && yyjson_arr_size(v) == 2 &&
             modelcmd::parse_i32(yyjson_arr_get(v, 0), -kMaxTextureSide, 2 * kMaxTextureSide, &x.x) &&
             modelcmd::parse_i32(yyjson_arr_get(v, 1), -kMaxTextureSide, 2 * kMaxTextureSide, &x.y);
        points.push_back(x);
        if (!ok) {
            break;
        }
    }
    if (!ok || (tool == PixelTool::Rect && points.size() != 2)) {
        *error = "'points' is [[x, y], ...] in pixels from the top left; a rect takes two corners";
        return VF_ERR_INVALID_ARG;
    }
    BoxModel next = e.boxes.model;
    BoxTexture* t = slot_from(e, p, next, error);
    if (!t)
        return VF_ERR_NOT_FOUND;
    if (!t->image) {
        *error = std::format("texture '{}' has no picture: box.texture.add makes one", t->slot);
        return VF_ERR_VALIDATION;
    }
    auto image = std::make_shared<model::Image>(*t->image);
    const u32 changed = paint(*image, tool, points, color);
    if (changed > 0) {
        t->image = std::move(image);
        t->dirty = true;
        const std::string slot = t->slot;
        push_box_edit(e.boxes, std::exchange(e.boxes.model, std::move(next)), slot, more);
        sync_boxes(e, false);
    }
    out.begin_object();
    out.key("changed");
    out.u64(changed);
    out.key("undo");
    out.u64(e.boxes.undo.size());
    out.end_object();
    return VF_OK;
}

VfResult texture_pixels(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"slot"}, error))
        return VF_ERR_INVALID_ARG;
    const BoxTexture* t = slot_from(e, p, e.boxes.model, error);
    if (!t)
        return VF_ERR_NOT_FOUND;
    if (!t->image) {
        *error = std::format("texture '{}' has no picture", t->slot);
        return VF_ERR_VALIDATION;
    }
    constexpr std::string_view kLetters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    std::vector<u32> colors;
    std::vector<std::string> rows;
    for (i32 y = 0; y < t->image->height; ++y) {
        rows.emplace_back();
        for (i32 x = 0; x < t->image->width; ++x) {
            const u32 c = t->image->at(x, y);
            if (c >> 24 == 0) {
                rows.back() += '.';
                continue;
            }
            const auto it = std::find(colors.begin(), colors.end(), c);
            const usize k = static_cast<usize>(it - colors.begin());
            if (it == colors.end() && colors.size() < kLetters.size()) {
                colors.push_back(c);
            }
            rows.back() += k < kLetters.size() ? kLetters[k] : '?';
        }
    }
    out.begin_object();
    out.key("rows");
    out.begin_array();
    for (const std::string& r : rows) {
        out.string(r);
    }
    out.end_array();
    out.key("legend");
    out.begin_object();
    for (usize i = 0; i < colors.size(); ++i) {
        out.key(kLetters.substr(i, 1));
        const u32 c = colors[i];
        out.string(std::format("#{:02x}{:02x}{:02x}{:02x}", c & 255, c >> 8 & 255, c >> 16 & 255, c >> 24));
    }
    out.end_object();
    out.end_object();
    return VF_OK;
}

VfResult box_show(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"state"}, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    if (yyjson_val* s = params::get(p, "state")) {
        if (!yyjson_is_obj(s)) {
            *error = "'state' is { property: value }; properties that are not named show everything";
            return VF_ERR_INVALID_ARG;
        }
        e.boxes.state.clear();
        usize i, n;
        yyjson_val *key, *val;
        yyjson_obj_foreach(s, i, n, key, val) {
            e.boxes.state.emplace_back(text_of(key), text_of(val));
        }
    }
    sync_boxes(e, true);
    out.begin_object();
    out.key("faces");
    out.u64(e.boxes.plates.size());
    out.end_object();
    return VF_OK;
}

VfResult history(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error, bool forward) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    if (!undo_box_edit(e.boxes, forward)) {
        *error = forward ? "nothing to redo" : "nothing to undo";
        return VF_ERR_VALIDATION;
    }
    sync_boxes(e, false);
    write_model(e, out);
    return VF_OK;
}
VfResult box_undo(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    return history(e, p, out, error, false);
}
VfResult box_redo(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    return history(e, p, out, error, true);
}

} // namespace

#define VF_X_VEC3 R"({"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3})"
#define VF_X_FACES                                                                                           \
    R"({"type":"object","description":"all, north, east, south, west, up, down: { texture, uv: [left, top, right, bottom] in 1/16 of the picture or null = by position, rotation: 0/90/180/270, cull } or null = no face"})"
#define VF_X_ELEMENT                                                                                         \
    R"("name":{"type":"string"},"from":)" VF_X_VEC3 R"(,"to":)" VF_X_VEC3 R"(,"angles":)" VF_X_VEC3          \
    R"(,"origin":)" VF_X_VEC3 R"(,"faces":)" VF_X_FACES                                                      \
    R"(,"when":{"type":["object","null"]},"wind":{"type":"number","minimum":0,"maximum":1})"

void register_box_commands(VfEngine& e) {
    constexpr u32 kAi = VF_CMD_FLAG_AI_EXPOSED;
    constexpr const char* kNone = R"({"type":"object","properties":{},"additionalProperties":false})";
    const NativeCommandDesc list[] = {
        {"box.new", CmdKind::Command, kAi,
         "Starts a block model of boxes with textures: for what does not fit the 16-voxel grid of families "
         "(plants, "
         "thin and turned parts). The block is 0..16 on each axis, north is -Z. texture_size: pixels of new "
         "textures.",
         R"({"type":"object","properties":{"name":{"type":"string"},"texture_size":{"type":"array","items":{"type":"integer","minimum":1,"maximum":256},"minItems":2,"maxItems":2,"default":[16,16]},"discard":{"type":"boolean","default":false}},"additionalProperties":false})",
         box_new},
        {"box.open", CmdKind::Command, kAi,
         "Opens a block model (models/*.toml), a Blockbench project (*.bbmodel) or a Java block model "
         "(*.json).",
         R"({"type":"object","properties":{"path":{"type":"string"},"discard":{"type":"boolean","default":false}},"required":["path"],"additionalProperties":false})",
         box_open},
        {"box.save", CmdKind::Command, kAi,
         "Saves the model and its changed textures (PNG, in the textures/ of a pack or next to the model).",
         R"({"type":"object","properties":{"path":{"type":"string","description":"<name>.toml"}},"additionalProperties":false})",
         box_save},
        {"box.info", CmdKind::Query, kAi, "The open box model: textures, elements with faces and UV.", kNone,
         box_info},
        {"box.show", CmdKind::Command, kAi,
         "Shows the model in the viewport, as in a block state: elements whose `when` differs are hidden.",
         R"({"type":"object","properties":{"state":{"type":"object","description":"property: value; {} shows everything"}},"additionalProperties":false})",
         box_show},
        {"box.add", CmdKind::Command, kAi,
         "Adds boxes, in 1/16 of a block; angles in degrees about X, Y, Z around origin. One undo step.",
         R"({"type":"object","properties":{"elements":{"type":"array","items":{"type":"object","properties":{)" VF_X_ELEMENT
         R"(},"required":["from","to"]}}},"required":["elements"],"additionalProperties":false})",
         box_add},
        {"box.set", CmdKind::Command, kAi,
         "Changes the given fields of boxes. One undo step; continue = true joins the previous box.set.",
         R"({"type":"object","properties":{"elements":{"type":"array","items":{"type":"object","properties":{"index":{"type":"integer","minimum":0},)" VF_X_ELEMENT
         R"(},"required":["index"]}},"continue":{"type":"boolean","default":false}},"required":["elements"],"additionalProperties":false})",
         box_set},
        {"box.remove", CmdKind::Command, kAi, "Removes boxes.",
         R"({"type":"object","properties":{"indices":{"type":"array","items":{"type":"integer","minimum":0}}},"required":["indices"],"additionalProperties":false})",
         box_remove},
        {"box.texture.add", CmdKind::Command, kAi, "Adds a texture: a file, or a new picture of one colour.",
         R"({"type":"object","properties":{"slot":{"type":"string"},"path":{"type":"string"},"color":{"type":"string","description":"#rrggbb, #rrggbbaa or none"},"size":{"type":"array","items":{"type":"integer","minimum":1,"maximum":256},"minItems":2,"maxItems":2}},"required":["slot"],"additionalProperties":false})",
         texture_add},
        {"box.texture.remove", CmdKind::Command, kAi, "Removes a texture from the model; its file stays.",
         R"({"type":"object","properties":{"slot":{"type":"string"}},"required":["slot"],"additionalProperties":false})",
         texture_remove},
        {"box.texture.paint", CmdKind::Command, kAi,
         "Paints pixels: pencil (points), line (through points), rect (two corners, filled), fill (area of "
         "one "
         "colour), replace (the colour everywhere). continue = true joins the last stroke in the history.",
         R"({"type":"object","properties":{"slot":{"type":"string"},"tool":{"type":"string","enum":["pencil","line","rect","fill","replace"],"default":"pencil"},"points":{"type":"array","items":{"type":"array","items":{"type":"integer"},"minItems":2,"maxItems":2}},"color":{"type":"string"},"continue":{"type":"boolean","default":false}},"required":["slot","points","color"],"additionalProperties":false})",
         texture_paint},
        {"box.texture.pixels", CmdKind::Query, kAi,
         "A texture as text: a letter per colour, '.' is see-through.",
         R"({"type":"object","properties":{"slot":{"type":"string"}},"required":["slot"],"additionalProperties":false})",
         texture_pixels},
        {"box.undo", CmdKind::Command, kAi, "Undoes the last change of the box model.", kNone, box_undo},
        {"box.redo", CmdKind::Command, kAi, "Repeats what box.undo took back.", kNone, box_redo},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
