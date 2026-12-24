// Built-in GPU and viewport commands: gpu.info, view.*, profiler.frame_stats (phase 3, editor
// stage E1). docs/architecture/05-rendering.md, 11-voxel-editor.md ("Вьюпорт").
#include "app/engine.h"
#include "app/viewport.h"
#include "command/commands.h"
#include "command/params.h"
#include "command/view_common.h"
#include "editor/editor.h"
#include "editor/launcher_window.h"
#include "model/model.h"
#include "platform/platform.h"
#include "platform/window.h"
#include "render/renderer.h"
#include "voxel/raycast.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <stb_image_write.h>
#include <yyjson.h>

namespace vf {
namespace {

using viewcmd::get_renderer;

#if defined(VF_DEV)
constexpr bool kValidation = true;
#else
constexpr bool kValidation = false;
#endif

constexpr f32 kPi = 3.14159265358979f;
constexpr f32 kDeg = kPi / 180.0f;

// Viewport size: the window's, or the default window size when headless.
bool get_number(yyjson_val* p, const char* key, f64 lo, f64 hi, f64* out, bool* given, std::string* error) {
    yyjson_val* v = params::get(p, key);
    *given = v != nullptr;
    if (!v) {
        return true;
    }
    if (!yyjson_is_num(v) || !(yyjson_get_num(v) >= lo && yyjson_get_num(v) <= hi)) {
        *error = std::format("'{}' must be a number in {}..{}", key, lo, hi);
        return false;
    }
    *out = yyjson_get_num(v);
    return true;
}

bool get_fvec3(yyjson_val* p, const char* key, render::Vec3* out, bool* given, std::string* error) {
    yyjson_val* v = params::get(p, key);
    *given = v != nullptr;
    if (!v) {
        return true;
    }
    if (!yyjson_is_arr(v) || yyjson_arr_size(v) != 3 || !yyjson_is_num(yyjson_arr_get(v, 0)) ||
        !yyjson_is_num(yyjson_arr_get(v, 1)) || !yyjson_is_num(yyjson_arr_get(v, 2))) {
        *error = std::format("'{}' must be [x, y, z] (numbers)", key);
        return false;
    }
    *out = {static_cast<f32>(yyjson_get_num(yyjson_arr_get(v, 0))),
            static_cast<f32>(yyjson_get_num(yyjson_arr_get(v, 1))),
            static_cast<f32>(yyjson_get_num(yyjson_arr_get(v, 2)))};
    return std::isfinite(out->x) && std::isfinite(out->y) && std::isfinite(out->z);
}

bool get_ivec3(yyjson_val* v, IVec3* out) {
    if (!v || !yyjson_is_arr(v) || yyjson_arr_size(v) != 3) {
        return false;
    }
    i32* dst[3] = {&out->x, &out->y, &out->z};
    for (usize i = 0; i < 3; ++i) {
        yyjson_val* x = yyjson_arr_get(v, i);
        if (!yyjson_is_int(x) || yyjson_get_sint(x) < -model::kModelCoordLimit ||
            yyjson_get_sint(x) >= model::kModelCoordLimit) {
            return false;
        }
        *dst[i] = static_cast<i32>(yyjson_get_sint(x));
    }
    return true;
}

void write_vec3(JsonWriter& out, const char* key, render::Vec3 v) {
    out.key(key);
    out.begin_array();
    out.f64(v.x);
    out.f64(v.y);
    out.f64(v.z);
    out.end_array();
}
void write_ivec3(JsonWriter& out, const char* key, IVec3 v) {
    out.key(key);
    out.begin_array();
    out.i64(v.x);
    out.i64(v.y);
    out.i64(v.z);
    out.end_array();
}

void write_camera(JsonWriter& out, const render::OrbitCamera& c) {
    out.begin_object();
    write_vec3(out, "target", c.target);
    out.key("yaw");
    out.f64(std::round(c.yaw / kDeg * 1000.0) / 1000.0);
    out.key("pitch");
    out.f64(std::round(c.pitch / kDeg * 1000.0) / 1000.0);
    out.key("distance");
    out.f64(c.distance);
    out.key("ortho");
    out.boolean(c.ortho);
    write_vec3(out, "eye", c.eye());
    out.end_object();
}

// ---- gpu.info ----

VfResult gpu_info(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    render::Renderer* r = get_renderer(e, error);
    if (!r)
        return VF_ERR_NOT_IMPLEMENTED;
    const render::GpuInfo& g = r->info();
    out.begin_object();
    out.key("device");
    out.string(g.device_name);
    out.key("type");
    out.string(g.device_type);
    out.key("driver");
    out.string(g.driver);
    out.key("vulkan");
    out.string(std::format("{}.{}.{}", VK_API_VERSION_MAJOR(g.api_version),
                           VK_API_VERSION_MINOR(g.api_version), VK_API_VERSION_PATCH(g.api_version)));
    out.key("devices");
    out.u64(g.device_count);
    out.key("validation");
    out.boolean(g.validation);
    out.key("windowed");
    out.boolean(e.window != nullptr);
    out.end_object();
    return VF_OK;
}

// ---- view.camera ----

VfResult view_camera(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {"view", "frame", "target", "yaw", "pitch", "distance", "ortho"}, error))
        return VF_ERR_INVALID_ARG;
    render::OrbitCamera cam = e.view.camera;
    std::string_view view;
    if (!params::get_str(p, "view", &view, error, false))
        return VF_ERR_INVALID_ARG;
    if (!view.empty()) {
        render::OrbitCamera::View v;
        bool opposite = false;
        const std::string name(view);
        if (!render::OrbitCamera::parse_view(name.c_str(), &v, &opposite)) {
            *error =
                "'view' must be front, back, right, left, top, bottom, three_quarter or three_quarter_back";
            return VF_ERR_INVALID_ARG;
        }
        cam.set_view(v, opposite);
    }
    bool frame = false, given = false;
    if (!params::get_bool(p, "frame", false, &frame, error))
        return VF_ERR_INVALID_ARG;
    render::Vec3 target;
    if (!get_fvec3(p, "target", &target, &given, error))
        return VF_ERR_INVALID_ARG;
    if (given)
        cam.target = target;
    f64 x = 0;
    if (!get_number(p, "yaw", -36000, 36000, &x, &given, error))
        return VF_ERR_INVALID_ARG;
    if (given)
        cam.yaw = static_cast<f32>(x) * kDeg;
    if (!get_number(p, "pitch", -90, 90, &x, &given, error))
        return VF_ERR_INVALID_ARG;
    if (given)
        cam.pitch = std::clamp(static_cast<f32>(x) * kDeg, -kPi * 0.5f + 1e-4f, kPi * 0.5f - 1e-4f);
    if (!get_number(p, "distance", 0.5, 100000, &x, &given, error))
        return VF_ERR_INVALID_ARG;
    if (given)
        cam.distance = static_cast<f32>(x);
    if (params::get(p, "ortho")) {
        bool ortho = false;
        if (!params::get_bool(p, "ortho", false, &ortho, error))
            return VF_ERR_INVALID_ARG;
        cam.ortho = ortho;
    }
    e.view.camera = cam;
    if (frame) {
        viewport_frame_model(e);
    }
    if (e.view.world) {
        e.view.world_framed = true;
    } else if (const model::Document* d = e.models.active()) {
        e.view.framed_doc = d->id; // an explicit camera is not overridden by the first-sight fit
    }
    write_camera(out, e.view.camera);
    return VF_OK;
}

// ---- view.settings ----

VfResult view_settings(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    PictureSettings s = e.picture;
    bool ao = e.view.ao;
    u64 fps = s.max_fps;
    u64 shadows = s.shadows;
    const auto number = [&](const char* key, f32 min, f32 max, f32* to) {
        yyjson_val* v = params::get(p, key);
        if (!v) {
            return true;
        }
        const f64 x = yyjson_is_num(v) ? yyjson_get_num(v) : -1.0;
        if (!(x >= static_cast<f64>(min) && x <= static_cast<f64>(max))) {
            *error = std::format("'{}' must be a number {}..{}", key, min, max);
            return false;
        }
        *to = static_cast<f32>(x);
        return true;
    };
    if (!params::check_keys(p,
                            {"vsync", "fullscreen", "max_fps", "scale", "plants", "leaves", "far", "ao",
                             "shadows", "ui_scale"},
                            error) ||
        !params::get_bool(p, "vsync", s.vsync, &s.vsync, error) ||
        !params::get_bool(p, "fullscreen", s.fullscreen, &s.fullscreen, error) ||
        !params::get_u64(p, "max_fps", fps, 0, 1000, &fps, error) ||
        !number("scale", 0.25f, 1.0f, &s.scale) || !number("plants", 0.0f, 4096.0f, &s.plants) ||
        !number("leaves", 0.0f, 4096.0f, &s.leaves) || !number("far", 0.0f, 8000.0f, &s.far) ||
        !params::get_bool(p, "ao", ao, &ao, error) ||
        !params::get_u64(p, "shadows", shadows, 0, 3, &shadows, error) ||
        !number("ui_scale", 0.5f, 2.0f, &s.ui_scale)) {
        return VF_ERR_INVALID_ARG;
    }
    if (fps != 0 && fps < 10) {
        *error = "'max_fps' must be 0 (no limit) or 10..1000";
        return VF_ERR_INVALID_ARG;
    }
    if (shadows == 1) {
        *error = "'shadows' must be 0 (none), 2 (72 m) or 3 (200 m)";
        return VF_ERR_INVALID_ARG;
    }
    s.max_fps = static_cast<u32>(fps);
    s.shadows = static_cast<u32>(shadows);
    e.picture = s;
    e.view.ao = ao;
    apply_picture_settings(e);
    out.begin_object();
    out.key("vsync");
    out.boolean(s.vsync);
    out.key("fullscreen");
    out.boolean(s.fullscreen);
    out.key("max_fps");
    out.u64(s.max_fps);
    out.key("scale");
    out.f64(static_cast<f64>(s.scale));
    out.key("plants");
    out.f64(static_cast<f64>(s.plants));
    out.key("leaves");
    out.f64(static_cast<f64>(s.leaves));
    out.key("far");
    out.f64(static_cast<f64>(s.far));
    out.key("ao");
    out.boolean(ao);
    out.key("shadows");
    out.u64(s.shadows);
    out.key("ui_scale");
    out.f64(static_cast<f64>(s.ui_scale));
    out.end_object();
    return VF_OK;
}

// ---- view.options / view.clip ----

VfResult view_options(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(
            p, {"grid", "ao", "xray", "selection", "local", "shading", "sun", "shadows", "glow"}, error))
        return VF_ERR_INVALID_ARG;
    if (!params::get_bool(p, "grid", e.view.grid, &e.view.grid, error) ||
        !params::get_bool(p, "ao", e.view.ao, &e.view.ao, error) ||
        !params::get_bool(p, "xray", e.view.xray, &e.view.xray, error) ||
        !params::get_bool(p, "selection", e.view.selection, &e.view.selection, error) ||
        !viewcmd::get_lighting(p, &e.view.light, error))
        return VF_ERR_INVALID_ARG;
    if (yyjson_val* v = params::get(p, "local")) {
        std::vector<u32> parts;
        model::Document* d = e.models.active();
        if (!yyjson_is_arr(v)) {
            *error = "'local' must be an array of part ids or names (empty: show all parts)";
            return VF_ERR_INVALID_ARG;
        }
        usize i, n;
        yyjson_val* x;
        yyjson_arr_foreach(v, i, n, x) {
            const model::Part* part =
                !d                  ? nullptr
                : yyjson_is_uint(x) ? d->model.find_part(static_cast<u32>(yyjson_get_uint(x)))
                : yyjson_is_str(x)  ? d->model.find_part(std::string_view(yyjson_get_str(x)))
                                    : nullptr;
            if (!part) {
                *error = std::format("local[{}]: no such part (see model.part.list)", i);
                return VF_ERR_NOT_FOUND;
            }
            parts.push_back(part->id);
        }
        e.view.local = std::move(parts);
    }
    out.begin_object();
    out.key("grid");
    out.boolean(e.view.grid);
    out.key("ao");
    out.boolean(e.view.ao);
    out.key("xray");
    out.boolean(e.view.xray);
    out.key("selection");
    out.boolean(e.view.selection);
    out.key("shading");
    out.string(viewcmd::shading_name(e.view.light.shading));
    out.key("sun");
    out.begin_array();
    out.f64(std::round(static_cast<f64>(e.view.light.sun_yaw / kDeg) * 10.0) / 10.0);
    out.f64(std::round(static_cast<f64>(e.view.light.sun_pitch / kDeg) * 10.0) / 10.0);
    out.end_array();
    out.key("shadows");
    out.boolean(e.view.light.shadows);
    out.key("glow");
    out.boolean(e.view.light.glow);
    out.key("local");
    out.begin_array();
    for (const u32 id : e.view.local) {
        out.u64(id);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult view_timeline(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {"clip", "frame", "play", "pose", "onion"}, error))
        return VF_ERR_INVALID_ARG;
    model::Document* d = e.models.active();
    if (!d) {
        *error = "no open model";
        return VF_ERR_NOT_FOUND;
    }
    u32 clip = d->clip;
    if (yyjson_val* v = params::get(p, "clip")) {
        const model::Clip* c =
            yyjson_is_uint(v)  ? d->model.rig.find_clip(static_cast<u32>(yyjson_get_uint(v)))
            : yyjson_is_str(v) ? d->model.rig.find_clip(std::string_view(yyjson_get_str(v)))
                               : nullptr;
        if (!c && !(yyjson_is_uint(v) && yyjson_get_uint(v) == 0)) {
            *error = "no such clip (see model.clip.list); 0 shows no clip";
            return VF_ERR_NOT_FOUND;
        }
        clip = c ? c->id : 0;
    }
    bool play = false, pose = e.view.pose;
    if (!params::get_bool(p, "play", e.view.playing, &play, error) ||
        !params::get_bool(p, "pose", pose || params::get(p, "clip") || params::get(p, "frame"), &pose, error))
        return VF_ERR_INVALID_ARG;
    f32 frame = clip == d->clip ? d->frame : 0;
    if (yyjson_val* v = params::get(p, "frame")) {
        if (!yyjson_is_num(v) || yyjson_get_num(v) < 0 || yyjson_get_num(v) > model::kMaxFrame) {
            *error = "'frame' must be a number from 0 (fractions show the pose between frames)";
            return VF_ERR_INVALID_ARG;
        }
        frame = static_cast<f32>(yyjson_get_num(v));
    }
    if (yyjson_val* v = params::get(p, "onion")) {
        i32 n[3] = {0, 0, e.view.onion_step};
        bool ok = yyjson_is_arr(v) && (yyjson_arr_size(v) == 2 || yyjson_arr_size(v) == 3);
        for (usize i = 0; ok && i < yyjson_arr_size(v); ++i) {
            yyjson_val* x = yyjson_arr_get(v, i);
            ok = yyjson_is_int(x) && yyjson_get_sint(x) >= (i == 2 ? 1 : 0) &&
                 yyjson_get_sint(x) <= (i == 2 ? 1000 : 8);
            n[i] = ok ? static_cast<i32>(yyjson_get_sint(x)) : 0;
        }
        if (!ok) {
            *error =
                "'onion' must be [before, after] or [before, after, step]: 0..8 ghosts, step 1..1000 frames";
            return VF_ERR_INVALID_ARG;
        }
        e.view.onion_before = n[0];
        e.view.onion_after = n[1];
        e.view.onion_step = n[2];
    }
    if (play && clip == 0) {
        *error = "there is no clip to play: give 'clip'";
        return VF_ERR_INVALID_ARG;
    }
    const bool moved = clip != d->clip || params::get(p, "frame");
    if (moved) {
        model::show_clip(*d, clip, frame);
    }
    e.view.pose = pose || play;
    if (play != e.view.playing || (play && moved)) {
        viewport_play(e, play);
    }
    out.begin_object();
    out.key("clip");
    out.u64(d->clip);
    out.key("frame");
    out.f64(static_cast<f64>(d->frame));
    out.key("playing");
    out.boolean(e.view.playing);
    out.key("pose");
    out.boolean(e.view.pose);
    out.key("onion");
    out.begin_array();
    for (const i32 x : {e.view.onion_before, e.view.onion_after, e.view.onion_step}) {
        out.i64(x);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult view_cursor(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {"position", "to"}, error))
        return VF_ERR_INVALID_ARG;
    std::string_view to;
    if (!params::get_str(p, "to", &to, error, false))
        return VF_ERR_INVALID_ARG;
    model::Vec3 at = e.view.cursor;
    const model::Document* d = e.models.active();
    auto middle = [&](const IBox& b, IVec3 o) {
        at = {static_cast<f32>(b.min.x + b.max.x + 1) * 0.5f + static_cast<f32>(o.x),
              static_cast<f32>(b.min.y + b.max.y + 1) * 0.5f + static_cast<f32>(o.y),
              static_cast<f32>(b.min.z + b.max.z + 1) * 0.5f + static_cast<f32>(o.z)};
    };
    if (yyjson_val* v = params::get(p, "position")) {
        for (usize i = 0; i < 3; ++i) {
            yyjson_val* x = yyjson_arr_get(v, i);
            if (!yyjson_is_num(x) || yyjson_arr_size(v) != 3 ||
                std::abs(yyjson_get_num(x)) > model::kModelCoordLimit) {
                *error = "'position' must be [x, y, z] (model voxels, fractions allowed)";
                return VF_ERR_INVALID_ARG;
            }
            at[i] = static_cast<f32>(yyjson_get_num(x));
        }
    } else if (to == "origin") {
        at = {};
    } else if (to == "part" || to == "selection") {
        const model::Part* part =
            d ? d->model.find_part(to == "part" ? d->active_part : d->selection.part) : nullptr;
        const IBox b = !part                       ? IBox::none()
                       : to == "part"              ? part->shown().bounds()
                       : d->selection.count() == 0 ? IBox::none()
                                                   : d->selection.mask.bounds();
        if (b.empty()) {
            *error = to == "part" ? "the active part is empty" : "nothing is selected";
            return VF_ERR_INVALID_ARG;
        }
        middle(b, part->offset);
    } else if (!to.empty()) {
        *error = "'to' must be \"origin\", \"part\" or \"selection\"";
        return VF_ERR_INVALID_ARG;
    }
    e.view.cursor = at;
    out.begin_object();
    out.key("position");
    out.begin_array();
    for (const f32 x : at) {
        out.f64(static_cast<f64>(x));
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult view_clip(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {"min", "max", "axis", "layer", "off"}, error))
        return VF_ERR_INVALID_ARG;
    bool off = false;
    if (!params::get_bool(p, "off", false, &off, error))
        return VF_ERR_INVALID_ARG;
    const bool has_box = params::get(p, "min") || params::get(p, "max");
    yyjson_val* layer = params::get(p, "layer");
    if (off + has_box + (layer != nullptr) > 1) {
        *error = "give one of: min + max (a box), axis + layer (one slice), off";
        return VF_ERR_INVALID_ARG;
    }
    constexpr i32 kBig = model::kModelCoordLimit;
    if (off) {
        e.view.clip = false;
    } else if (has_box) {
        IVec3 a, b;
        if (!get_ivec3(params::get(p, "min"), &a) || !get_ivec3(params::get(p, "max"), &b)) {
            *error = "'min' and 'max' must both be [x, y, z] (integers)";
            return VF_ERR_INVALID_ARG;
        }
        e.view.clip = true;
        e.view.clip_box = {min3(a, b), max3(a, b)};
    } else if (layer) {
        std::string_view axis;
        if (!params::get_str(p, "axis", &axis, error, false))
            return VF_ERR_INVALID_ARG;
        if (axis.empty())
            axis = "y";
        if (axis != "x" && axis != "y" && axis != "z") {
            *error = "'axis' must be \"x\", \"y\" or \"z\"";
            return VF_ERR_INVALID_ARG;
        }
        if (!yyjson_is_int(layer)) {
            *error = "'layer' must be an integer";
            return VF_ERR_INVALID_ARG;
        }
        const i32 at = static_cast<i32>(std::clamp<i64>(yyjson_get_sint(layer), -kBig, kBig - 1));
        IBox b{{-kBig, -kBig, -kBig}, {kBig - 1, kBig - 1, kBig - 1}};
        const int a = axis[0] - 'x';
        (a == 0 ? b.min.x : a == 1 ? b.min.y : b.min.z) = at;
        (a == 0 ? b.max.x : a == 1 ? b.max.y : b.max.z) = at;
        e.view.clip = true;
        e.view.clip_box = b;
    } else if (params::get(p, "axis")) {
        *error = "'axis' needs 'layer'";
        return VF_ERR_INVALID_ARG;
    }
    out.begin_object();
    out.key("clip");
    out.boolean(e.view.clip);
    if (e.view.clip) {
        write_ivec3(out, "min", e.view.clip_box.min);
        write_ivec3(out, "max", e.view.clip_box.max);
    }
    out.end_object();
    return VF_OK;
}

// ---- view.pick ----

VfResult view_pick(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {"x", "y", "width", "height", "origin", "direction"}, error))
        return VF_ERR_INVALID_ARG;
    model::Document* d = e.models.active();
    if (!d && !e.view.world) {
        *error = "no open model: call model.new (or model.open) first";
        return VF_ERR_NOT_FOUND;
    }
    render::Vec3 origin, dir;
    bool has_origin = false, has_dir = false;
    if (!get_fvec3(p, "origin", &origin, &has_origin, error) ||
        !get_fvec3(p, "direction", &dir, &has_dir, error))
        return VF_ERR_INVALID_ARG;
    if (has_origin != has_dir) {
        *error = "'origin' and 'direction' go together";
        return VF_ERR_INVALID_ARG;
    }
    if (!has_origin) {
        // A pixel of the viewport (the window's size, or 1280x720 headless; or width/height).
        u32 w = 0, h = 0;
        viewport_size(e, &w, &h);
        u64 vw = w, vh = h;
        if (!params::get_u64(p, "width", w, 1, 16384, &vw, error) ||
            !params::get_u64(p, "height", h, 1, 16384, &vh, error))
            return VF_ERR_INVALID_ARG;
        f64 px = 0, py = 0;
        bool gx = false, gy = false;
        if (!get_number(p, "x", 0, static_cast<f64>(vw), &px, &gx, error) ||
            !get_number(p, "y", 0, static_cast<f64>(vh), &py, &gy, error))
            return VF_ERR_INVALID_ARG;
        if (!gx || !gy) {
            *error = "give x and y (pixels, top-left origin) or origin and direction (model voxels)";
            return VF_ERR_INVALID_ARG;
        }
        (void)viewport_scene(e); // the camera the next frame would show (fits a new model)
        viewport_ray(e, static_cast<f32>(px), static_cast<f32>(py), static_cast<u32>(vw),
                     static_cast<u32>(vh), &origin, &dir);
    }
    if (e.view.world) {
        world::VoxelRayHit hit;
        const bool found = viewport_pick_world(e, origin, dir, &hit);
        out.begin_object();
        out.key("hit");
        out.boolean(found);
        if (found) {
            constexpr IVec3 kNormals[7] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0},
                                           {0, 0, 1}, {0, 0, -1}, {0, 0, 0}};
            write_ivec3(out, "voxel", hit.voxel);
            write_ivec3(out, "normal", kNormals[hit.face]);
            write_ivec3(out, "place", hit.voxel + kNormals[hit.face]);
            out.key("state");
            out.string(e.voxels.registry.state_name(hit.state));
            out.key("distance");
            out.f64(hit.distance);
        }
        write_vec3(out, "origin", origin);
        write_vec3(out, "direction", render::normalize(dir));
        out.end_object();
        return VF_OK;
    }
    const ViewportHit best = viewport_pick(e, origin, dir);
    const bool found = best.hit;
    const model::Part* best_part = best.part;
    out.begin_object();
    out.key("hit");
    out.boolean(found);
    if (found) {
        write_ivec3(out, "voxel", best.voxel);
        write_ivec3(out, "normal", best.normal);
        write_ivec3(out, "place", best.voxel + best.normal); // where a new voxel would go
        out.key("part");
        out.string(best_part->name);
        out.key("color");
        out.u64(best.value);
        if (best.value < d->model.palette.size()) {
            const model::PaletteEntry& c = d->model.palette[best.value];
            out.key("hex");
            out.string(model::format_hex_color(c));
            if (!c.name.empty()) {
                out.key("color_name");
                out.string(c.name);
            }
        }
        out.key("distance");
        out.f64(best.t);
    }
    write_vec3(out, "origin", origin);
    write_vec3(out, "direction", render::normalize(dir));
    out.end_object();
    return VF_OK;
}

// ---- view.screenshot ----

void png_append(void* ctx, void* data, int size) {
    static_cast<std::string*>(ctx)->append(static_cast<const char*>(data), static_cast<usize>(size));
}

VfResult view_screenshot(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {"path", "width", "height", "view", "grid", "window", "ui"}, error))
        return VF_ERR_INVALID_ARG;
    std::string_view path, view;
    u64 w = 0, h = 0;
    if (!params::get_str(p, "path", &path, error, true) || !params::get_str(p, "view", &view, error, false) ||
        !params::get_u64(p, "width", 512, 16, 4096, &w, error) ||
        !params::get_u64(p, "height", 512, 16, 4096, &h, error))
        return VF_ERR_INVALID_ARG;
    if (path.size() < 5 || path.substr(path.size() - 4) != ".png") {
        *error = "'path' must end with .png";
        return VF_ERR_INVALID_ARG;
    }
    if (view.empty())
        view = "current";
    bool window = false, with_ui = false;
    if (!params::get_bool(p, "ui", false, &with_ui, error))
        return VF_ERR_INVALID_ARG;
    if (with_ui && (!e.ui.ui || view != "current")) {
        *error = e.ui.ui ? "ui=true goes with view=current" : "ui=true: the game has no screens";
        return VF_ERR_INVALID_ARG;
    }
    if (!params::get_bool(p, "window", false, &window, error))
        return VF_ERR_INVALID_ARG;
    if (window) {
        // The window as the person sees it: the scene and the editor interface, one extra frame.
        if (!e.window || !e.renderer || !e.renderer->ready()) {
            *error =
                "window=true needs the windowed engine (vfhost --editor); headless, omit it for an offscreen "
                "shot";
            return VF_ERR_NOT_IMPLEMENTED;
        }
        if (e.editor && e.editor->in_frame()) {
            *error = "window=true cannot run from inside the editor interface";
            return VF_ERR_WRONG_PHASE;
        }
        render::Overlay overlay;
        if (e.editor) {
            e.editor->frame(e, platform::WindowEvents{});
            overlay = e.editor->overlay();
        } else if (e.launcher_window) {
            e.launcher_window->frame(e);
            overlay = e.launcher_window->overlay();
        } else if (e.ui.ui) {
            update_game_ui(e, e.renderer->width(), e.renderer->height());
            overlay = e.ui.ui->overlay(*e.renderer);
        }
        render::Scene ws = viewport_scene(e);
        std::vector<u8> rgba;
        if (!e.renderer->frame(ws, overlay.record ? &overlay : nullptr, &rgba) || rgba.empty()) {
            *error = "the window is minimised or its frame could not be read";
            return VF_ERR_UNKNOWN;
        }
        const u32 ww = e.renderer->width(), wh = e.renderer->height();
        std::string png;
        if (!stbi_write_png_to_func(png_append, &png, static_cast<int>(ww), static_cast<int>(wh), 4,
                                    rgba.data(), static_cast<int>(ww * 4))) {
            *error = "PNG encoding failed";
            return VF_ERR_UNKNOWN;
        }
        if (!platform::file_write_atomic(path, png, error))
            return VF_ERR_UNKNOWN;
        out.begin_object();
        out.key("path");
        out.string(path);
        out.key("width");
        out.u64(ww);
        out.key("height");
        out.u64(wh);
        out.key("bytes");
        out.u64(png.size());
        out.key("view");
        out.string("window");
        out.end_object();
        return VF_OK;
    }
    render::Renderer* r = get_renderer(e, error);
    if (!r)
        return VF_ERR_NOT_IMPLEMENTED;

    render::Scene scene = viewport_scene(e); // also fits the camera to a model seen the first time
    if (!params::get_bool(p, "grid", scene.grid, &scene.grid, error))
        return VF_ERR_INVALID_ARG;
    // Cameras of the shots: the current one, a named view fitted to the model, or a turntable of
    // four views (front, right, back, left at 30° from above) tiled 2x2.
    std::vector<render::OrbitCamera> cams;
    const render::OrbitCamera current = e.view.camera;
    if (scene.world.world) {
        scene.grid = false;
    }
    if (view == "current") {
        cams.push_back(current);
    } else if (view == "turntable4") {
        for (int k = 0; k < 4; ++k) {
            e.view.camera = current;
            viewport_frame_model(e);
            e.view.camera.yaw = static_cast<f32>(k) * kPi * 0.5f;
            e.view.camera.pitch = 30.0f * kDeg;
            cams.push_back(e.view.camera);
        }
    } else {
        render::OrbitCamera::View v;
        bool opposite = false;
        const std::string name(view);
        if (!render::OrbitCamera::parse_view(name.c_str(), &v, &opposite)) {
            *error =
                "'view' must be current, turntable4, front, back, right, left, top, bottom, three_quarter or "
                "three_quarter_back";
            return VF_ERR_INVALID_ARG;
        }
        e.view.camera = current;
        e.view.camera.set_view(v, opposite);
        viewport_frame_model(e);
        cams.push_back(e.view.camera);
    }
    e.view.camera = current; // screenshots do not move the viewport

    const u32 tw = static_cast<u32>(w), th = static_cast<u32>(h);
    const u32 cols = cams.size() == 4 ? 2 : 1, rows = cams.size() == 4 ? 2 : 1;
    std::vector<u8> image(usize{tw} * cols * th * rows * 4);
    std::vector<u8> tile;
    render::Overlay screens;
    if (with_ui) {
        update_game_ui(e, tw, th);
        screens = e.ui.ui->overlay(*r);
    }
    for (usize i = 0; i < cams.size(); ++i) {
        scene.camera = cams[i];
        if (!r->render_offscreen(scene, tw, th, &tile, error, with_ui ? &screens : nullptr))
            return VF_ERR_UNKNOWN;
        const usize ox = (i % cols) * tw, oy = (i / cols) * th;
        for (u32 y = 0; y < th; ++y) {
            std::memcpy(image.data() + ((oy + y) * tw * cols + ox) * 4, tile.data() + usize{y} * tw * 4,
                        usize{tw} * 4);
        }
    }
    std::string png;
    if (!stbi_write_png_to_func(png_append, &png, static_cast<int>(tw * cols), static_cast<int>(th * rows), 4,
                                image.data(), static_cast<int>(tw * cols * 4))) {
        *error = "PNG encoding failed";
        return VF_ERR_UNKNOWN;
    }
    if (!platform::file_write_atomic(path, png, error))
        return VF_ERR_UNKNOWN;
    out.begin_object();
    out.key("path");
    out.string(path);
    out.key("width");
    out.u64(tw * cols);
    out.key("height");
    out.u64(th * rows);
    out.key("bytes");
    out.u64(png.size());
    out.key("view");
    out.string(view);
    out.end_object();
    return VF_OK;
}

// ---- view.world ----

VfResult view_world(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {"show", "cut", "fly", "follow", "distance", "fov", "bob"}, error))
        return VF_ERR_INVALID_ARG;
    bool show = e.view.world, fly = e.view.fly, cut = e.view.cut;
    i32 cut_y = e.view.cut_y;
    if (!params::get_bool(p, "show", show, &show, error) || !params::get_bool(p, "fly", fly, &fly, error))
        return VF_ERR_INVALID_ARG;
    if (yyjson_val* v = params::get(p, "cut")) {
        constexpr i64 kLimit = voxel::kCoordLimit;
        if (yyjson_is_false(v)) {
            cut = false;
        } else if (yyjson_is_int(v) && yyjson_get_sint(v) >= -kLimit && yyjson_get_sint(v) <= kLimit) {
            cut = true;
            cut_y = static_cast<i32>(yyjson_get_sint(v));
        } else {
            *error = "'cut' must be a height (voxels at it and above are hidden) or false";
            return VF_ERR_INVALID_ARG;
        }
    }
    if (show && e.editor) {
        *error = "the editor window shows models: start the engine without --editor to see the world";
        return VF_ERR_NOT_IMPLEMENTED;
    }
    VfEntity follow = e.view.follow;
    f32 distance = e.view.follow_distance;
    if (yyjson_val* v = params::get(p, "follow")) {
        follow = yyjson_is_uint(v) ? yyjson_get_uint(v) : 0;
        const auto has = [&](VfComponentId c) { return e.world.has(follow, *e.world.component(c)); };
        if (!yyjson_is_false(v) &&
            (follow == 0 || !e.world.alive(follow) || !has(e.entities.transform) || !has(e.entities.look))) {
            *error = "'follow' must be an entity with core:transform and core:look, or false";
            return VF_ERR_NOT_FOUND;
        }
    }
    if (yyjson_val* v = params::get(p, "distance")) {
        distance = yyjson_is_num(v) ? static_cast<f32>(yyjson_get_num(v)) : -1.0f;
        if (!(distance >= 0 && distance <= 64)) {
            *error = "'distance' must be 0..64 metres";
            return VF_ERR_INVALID_ARG;
        }
    }
    f64 fov = static_cast<f64>(e.view.follow_fov), bob = static_cast<f64>(e.view.bob);
    bool given = false;
    if (!get_number(p, "fov", 20, 120, &fov, &given, error) ||
        !get_number(p, "bob", 0, 1, &bob, &given, error))
        return VF_ERR_INVALID_ARG;
    if (follow != 0 && fly) {
        *error = "the camera cannot fly and follow at the same time";
        return VF_ERR_INVALID_ARG;
    }
    if (fly && !show) {
        *error = "'fly' needs the world to be shown";
        return VF_ERR_INVALID_ARG;
    }
    if (!show) {
        viewport_set_fly(e, false);
    }
    viewport_show_world(e, show);
    viewport_set_fly(e, fly);
    e.view.cut = cut;
    e.view.cut_y = cut_y;
    if (follow != e.view.follow && follow != 0) {
        e.view.follow_before =
            *static_cast<const VfLook*>(e.world.get(follow, *e.world.component(e.entities.look)));
        e.view.world_framed = true; // no fitting to the world
    }
    if (follow == 0 && e.view.follow != 0) {
        e.view.camera.fov_y = render::OrbitCamera{}.fov_y;
    }
    e.view.follow = follow;
    e.view.follow_distance = distance;
    e.view.follow_fov = static_cast<f32>(fov);
    e.view.bob = static_cast<f32>(bob);
    out.begin_object();
    out.key("follow");
    if (follow != 0) {
        out.u64(follow);
    } else {
        out.boolean(false);
    }
    out.key("distance");
    out.f64(static_cast<f64>(distance));
    out.key("fov");
    out.f64(fov);
    out.key("bob");
    out.f64(bob);
    out.key("show");
    out.boolean(show);
    out.key("fly");
    out.boolean(fly);
    out.key("cut");
    if (cut) {
        out.i64(cut_y);
    } else {
        out.boolean(false);
    }
    out.end_object();
    return VF_OK;
}

// ---- profiler.frame_stats ----

VfResult profiler_frame_stats(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    if (!e.renderer || !e.renderer->ready()) {
        *error = "no frames drawn yet: the engine has no window and no screenshot was taken";
        return VF_ERR_NOT_FOUND;
    }
    const render::Renderer& r = *e.renderer;
    const render::FrameStats& s = r.stats();
    std::vector<f32> v(r.intervals(), r.intervals() + r.interval_count());
    std::sort(v.begin(), v.end());
    f64 sum = 0;
    for (const f32 x : v) {
        sum += x;
    }
    const f64 mean = v.empty() ? 0.0 : sum / static_cast<f64>(v.size());
    out.begin_object();
    out.key("frames");
    out.u64(s.frames);
    out.key("windowed");
    out.boolean(e.window != nullptr);
    out.key("frame_ms_mean");
    out.f64(mean);
    out.key("frame_ms_p99");
    out.f64(v.empty() ? 0.0
                      : static_cast<f64>(v[static_cast<usize>(0.99 * static_cast<f64>(v.size() - 1) + 0.5)]));
    out.key("fps");
    out.f64(mean > 0 ? 1000.0 / mean : 0.0);
    out.key("cpu_ms");
    out.f64(s.cpu_ms);
    out.key("gpu_ms");
    out.f64(s.gpu_ms);
    out.key("draws");
    out.u64(s.draws);
    out.key("quads_drawn");
    out.u64(s.quads_drawn);
    out.key("mesh");
    out.begin_object();
    out.key("bricks");
    out.u64(s.mesh.bricks);
    out.key("quads");
    out.u64(s.mesh.quads);
    out.key("meshed_last_frame");
    out.u64(s.mesh.meshed);
    out.key("pending");
    out.u64(s.mesh.pending);
    out.key("mesh_ms");
    out.f64(s.mesh.mesh_ms);
    out.key("arena_mb");
    out.f64(static_cast<f64>(s.mesh.arena_bytes) / (1024.0 * 1024.0));
    out.key("arena_used_mb");
    out.f64(static_cast<f64>(s.mesh.arena_used_bytes) / (1024.0 * 1024.0));
    out.end_object();
    out.key("world");
    out.begin_object();
    out.key("chunks");
    out.u64(s.world.chunks);
    out.key("visible");
    out.u64(s.world.visible);
    out.key("quads");
    out.u64(s.world.quads);
    out.key("quads_drawn");
    out.u64(s.world.quads_drawn);
    out.key("meshed_last_frame");
    out.u64(s.world.meshed);
    out.key("pending");
    out.u64(s.world.pending);
    out.key("model_quads");
    out.u64(s.world.models);
    out.key("lit_last_frame");
    out.u64(s.world.lit);
    out.key("dark");
    out.u64(s.world.dark);
    out.key("entity_parts");
    out.u64(s.entities.parts);
    out.key("entity_quads");
    out.u64(s.entities.quads);
    out.key("entity_draws");
    out.u64(s.entities.draws);
    out.key("mesh_ms");
    out.f64(s.world.mesh_ms);
    out.key("light_ms");
    out.f64(s.world.light_ms);
    out.key("cull_ms");
    out.f64(s.world.cull_ms);
    out.key("memory_mb");
    out.f64(static_cast<f64>(s.world.memory_bytes) / (1024.0 * 1024.0));
    out.key("memory_used_mb");
    out.f64(static_cast<f64>(s.world.memory_used_bytes) / (1024.0 * 1024.0));
    out.key("on_card");
    out.boolean(s.world.on_card);
    out.end_object();
    out.key("shadow_maps");
    out.u64(s.shadow_maps);
    out.key("occlusion");
    out.begin_object();
    out.key("asked");
    out.u64(s.occlusion_asked);
    out.key("hidden");
    out.u64(s.occlusion_hid);
    out.end_object();
    out.key("far");
    out.begin_object();
    out.key("tiles");
    out.u64(s.far.tiles);
    out.key("drawn");
    out.u64(s.far.drawn);
    out.key("pending");
    out.u64(s.far.pending);
    out.key("quads");
    out.u64(s.far.quads);
    out.key("quads_drawn");
    out.u64(s.far.quads_drawn);
    out.key("build_ms");
    out.f64(s.far.build_ms);
    out.end_object();
    out.end_object();
    return VF_OK;
}

constexpr const char* kNoParams = R"({"type":"object","properties":{},"additionalProperties":false})";

} // namespace

namespace viewcmd {

// The renderer: the window's, or (headless) an offscreen one created on first use.
render::Renderer* get_renderer(VfEngine& e, std::string* error) {
    if (e.renderer && e.renderer->ready()) {
        return e.renderer;
    }
    if (!e.renderer) {
        e.renderer = new render::Renderer();
        e.renderer->prefer_gpu(e.args.gpu);
        std::string why;
        if (!e.renderer->init_offscreen(&e.jobs, kValidation, &why)) {
            delete e.renderer;
            e.renderer = nullptr;
            *error = std::format("no GPU for rendering: {}", why);
            return nullptr;
        }
        return e.renderer;
    }
    *error = "the renderer failed to start (see the log)";
    return nullptr;
}

const char* shading_name(render::Shading s) {
    constexpr const char* kNames[] = {"solid", "studio", "sun", "game"};
    return kNames[static_cast<usize>(s)];
}

bool get_lighting(yyjson_val* p, render::Lighting* light, std::string* error) {
    render::Lighting l = *light;
    if (yyjson_val* v = params::get(p, "sun")) {
        yyjson_val *yaw = yyjson_arr_get(v, 0), *pitch = yyjson_arr_get(v, 1);
        if (yyjson_arr_size(v) != 2 || !yyjson_is_num(yaw) || !yyjson_is_num(pitch) ||
            !(std::abs(yyjson_get_num(yaw)) <= 3600) ||
            !(yyjson_get_num(pitch) >= 0 && yyjson_get_num(pitch) <= 90)) {
            *error = "'sun' must be [yaw, pitch] in degrees, pitch 0..90 above the horizon";
            return false;
        }
        l.sun_yaw = static_cast<f32>(yyjson_get_num(yaw)) * kDeg;
        l.sun_pitch = static_cast<f32>(yyjson_get_num(pitch)) * kDeg;
        if (l.shading != render::Shading::Game) {
            l.shading = render::Shading::Sun;
        }
    }
    std::string_view name = shading_name(l.shading);
    if (!params::get_str(p, "shading", &name, error, false) ||
        !params::get_bool(p, "shadows", l.shadows, &l.shadows, error) ||
        !params::get_bool(p, "glow", l.glow, &l.glow, error)) {
        return false;
    }
    if (name != "solid" && name != "studio" && name != "sun" && name != "game") {
        *error = "'shading' must be \"solid\", \"studio\", \"sun\" or \"game\"";
        return false;
    }
    l.shading = name == "solid"    ? render::Shading::Solid
                : name == "studio" ? render::Shading::Studio
                : name == "sun"    ? render::Shading::Sun
                                   : render::Shading::Game;
    *light = l;
    return true;
}

} // namespace viewcmd

void register_view_commands(VfEngine& e) {
    const NativeCommandDesc list[] =
        {
            {"gpu.info", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
             "The GPU in use (a discrete one is preferred): name, type, driver, Vulkan version, "
             "validation "
             "layers. "
             "Headless, the first call starts an offscreen GPU device.",
             kNoParams, gpu_info},
            {"view.camera", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
             "Reads or moves the viewport camera (orbit camera, Blender-style; units are model "
             "voxels, Y up, the "
             "model faces +Z). view: "
             "front|back|right|left|top|bottom|three_quarter|three_quarter_back sets the "
             "direction; frame=true fits the active model; target, yaw and pitch (degrees; yaw 0 "
             "looks at the "
             "front, "
             "pitch > 0 from above), distance and ortho set the rest. Returns the camera. The "
             "viewport fits each "
             "model once when it is first shown.",
             R"({"type":"object","properties":{"view":{"type":"string","enum":["front","back","right","left","top","bottom","three_quarter","three_quarter_back"]},"frame":{"type":"boolean"},"target":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"yaw":{"type":"number"},"pitch":{"type":"number","minimum":-90,"maximum":90},"distance":{"type":"number","minimum":0.5},"ortho":{"type":"boolean"}},"additionalProperties":false})",
             view_camera},
            {"view.options", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
             "Shading and overlays of the viewport. shading: solid (flat palette colours, for "
             "editing), studio "
             "(materials under a soft key light that follows the camera) or sun (materials under a "
             "sun fixed at "
             "sun "
             "[yaw, pitch]); shadows and glow of emissive voxels belong to these two; game: the sky, "
             "sun and "
             "colours of "
             "the voxel world, and the stand shows its blocks with the textures family.bake would "
             "write. "
             "Overlays: grid (floor "
             "grid and axes, X red, Z blue), ao (voxel ambient occlusion), xray "
             "(the model see-through, selections visible behind it), selection (tint the selected "
             "voxels) and "
             "local "
             "(Local view: show only these parts; [] shows all; the model itself does not change). "
             "Without params returns the current values.",
             R"({"type":"object","properties":{"grid":{"type":"boolean"},"ao":{"type":"boolean"},"xray":{"type":"boolean"},"selection":{"type":"boolean"},"local":{"type":"array","items":{"type":["integer","string"]}},)" VF_V_LIGHTING
             R"(},"additionalProperties":false})",
             view_options},
            {"view.settings", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
             "The picture as this computer can draw it: vsync, fullscreen, max_fps (0: no limit), scale "
             "(the "
             "world is drawn smaller and stretched, the interface stays sharp; the window only), plants "
             "(metres "
             "at which grass and flowers are gone, 0: never), leaves (metres from which leaves are drawn "
             "without holes, which is faster; 0: all of them), far (metres of simplified land beyond the "
             "loaded "
             "chunks, 0: none), ao (soft shadows in corners), shadows (of the sun while the clock runs: 0 "
             "none, 2 up to 72 m, 3 up to 200 m), ui_scale (of the "
             "game's screens). Only the view changes. Without params returns the current values.",
             R"({"type":"object","properties":{"vsync":{"type":"boolean"},"fullscreen":{"type":"boolean"},"max_fps":{"type":"integer","minimum":0,"maximum":1000},"scale":{"type":"number","minimum":0.25,"maximum":1},"plants":{"type":"number","minimum":0,"maximum":4096},"leaves":{"type":"number","minimum":0,"maximum":4096},"far":{"type":"number","minimum":0,"maximum":8000},"ao":{"type":"boolean"},"shadows":{"type":"integer","enum":[0,2,3]},"ui_scale":{"type":"number","minimum":0.5,"maximum":2}},"additionalProperties":false})",
             view_settings},
            {"view.timeline", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
             "What the viewport shows of the animation: clip (id or name; 0: none) at frame "
             "(fractions between "
             "frames), play (runs in real time), pose (false: the parts at rest), onion [before, "
             "after, step]: "
             "ghosts of nearby frames. Giving a clip or a frame turns pose on. view.screenshot and "
             "view.pick see "
             "the same. Without params returns the current state.",
             R"({"type":"object","properties":{"clip":{"type":["integer","string"]},"frame":{"type":"number","minimum":0},"play":{"type":"boolean"},"pose":{"type":"boolean"},"onion":{"type":"array","items":{"type":"integer"},"minItems":2,"maxItems":3}},"additionalProperties":false})",
             view_timeline},
            {"view.cursor", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
             "Reads or moves the 3D cursor: where new bones appear, a centre for "
             "model.part.transform. position "
             "(model voxels) or to: origin, part (centre of the active part), selection.",
             R"({"type":"object","properties":{"position":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"to":{"type":"string","enum":["origin","part","selection"]}},"additionalProperties":false})",
             view_cursor},
            {"view.clip", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
             "Section view: shows only voxels inside a box (min, max: model voxels, inclusive) or "
             "one layer "
             "(axis x|y|z, default y, and layer), so the inside of a model can be seen and picked; "
             "off=true "
             "shows "
             "everything. Only the view changes, never the model. Without params returns the current "
             "clip.",
             R"({"type":"object","properties":{"min":{"type":"array","items":{"type":"integer"},"minItems":3,"maxItems":3},"max":{"type":"array","items":{"type":"integer"},"minItems":3,"maxItems":3},"axis":{"type":"string","enum":["x","y","z"]},"layer":{"type":"integer"},"off":{"type":"boolean"}},"additionalProperties":false})",
             view_clip},
            {"view.world", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
             "Shows the voxel world in the viewport instead of the active model (the window without "
             "--editor "
             "starts so). show; cut: a height, voxels at it and above are hidden and the cut stone "
             "gets a dark "
             "lid (false: off); fly: free flight (Tab in the window: WASD, Q, E, right button to "
             "look). The "
             "world "
             "has a camera of its own: view.camera moves the one that is shown, frame=true fits it "
             "to the first "
             "source of interest or to the loaded chunks. view.screenshot and view.pick follow. Only "
             "the view "
             "changes. follow: the camera hangs behind the eye of an entity with core:look, distance "
             "metres away "
             "or nearer if a block is in the way. Without params returns the current state.",
             R"({"type":"object","properties":{"show":{"type":"boolean"},"cut":{"type":["integer","boolean"]},"fly":{"type":"boolean"},"follow":{"type":["integer","boolean"],"description":"entity, or false"},"distance":{"type":"number","minimum":0,"maximum":64,"default":4,"description":"under 0.7: first person, core:view_model instead of the own model"},"fov":{"type":"number","minimum":20,"maximum":120,"default":60,"description":"degrees, vertical; of the following camera"},"bob":{"type":"number","minimum":0,"maximum":1,"default":0,"description":"how much the first person sways while walking"}},"additionalProperties":false})", view_world},
            {"view.pick", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
             "The voxel under a pixel of the viewport (x, y from the top-left; the viewport is the "
             "window, or "
             "1280x720 headless, or width x height) or along a ray (origin, direction in model "
             "voxels): voxel, "
             "the face normal it was hit through, place (the empty cell in front of that face, where "
             "a new voxel "
             "would go), part and colour (of the world after view.world show: its state). Hidden "
             "parts and "
             "voxels outside view.clip are skipped.",
             R"({"type":"object","properties":{"x":{"type":"number"},"y":{"type":"number"},"width":{"type":"integer","minimum":1},"height":{"type":"integer","minimum":1},"origin":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3},"direction":{"type":"array","items":{"type":"number"},"minItems":3,"maxItems":3}},"additionalProperties":false})",
             view_pick},
            {"view.screenshot", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
             "Renders the active model (or the world after view.world show) offscreen (works "
             "headless) to a PNG "
             "file: view=current (the viewport "
             "camera; "
             "default), a named view fitted to the model (front, back, right, left, top, bottom, "
             "three_quarter, "
             "three_quarter_back) or turntable4 (front, right, back, left from 30 degrees above, "
             "tiled 2x2). "
             "width/height per view (default 512); grid overrides the overlay. The viewport camera "
             "is not moved. "
             "window=true instead captures the editor window as it looks (viewport and interface "
             "panels; "
             "windowed "
             "engine only).",
             R"({"type":"object","properties":{"path":{"type":"string"},"width":{"type":"integer","minimum":16,"maximum":4096,"default":512},"height":{"type":"integer","minimum":16,"maximum":4096,"default":512},"view":{"type":"string","enum":["current","turntable4","front","back","right","left","top","bottom","three_quarter","three_quarter_back"]},"grid":{"type":"boolean"},"window":{"type":"boolean","default":false},"ui":{"type":"boolean","default":false,"description":"with the screens of the game"}},"required":["path"],"additionalProperties":false})",
             view_screenshot},
            {"profiler.frame_stats", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
             "Rendering statistics: frames drawn, frame interval (mean, p99, fps; window only), CPU "
             "time to "
             "update "
             "meshes and record the last frame, its GPU time, draw calls and quads drawn, and the "
             "model's meshes "
             "(bricks, quads, bricks meshed last frame, pending, mesh time, GPU arena use); world: "
             "the same for "
             "the chunks of the voxel world.",
             kNoParams, profiler_frame_stats},
        };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
