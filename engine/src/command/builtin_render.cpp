// Pictures of models in files: view.render (a picture, a sprite sheet, a GIF), model.icons (a folder of
// models at once), model.check (phase 3 E5; ADR-050). They draw offscreen and leave the viewport as it is.
#include "app/viewport.h"
#include "command/model_common.h"
#include "command/view_common.h"
#include "model/check.h"
#include "model/file.h"
#include "platform/platform.h"
#include "render/gif.h"
#include "render/renderer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stb_image_write.h>

namespace vf {
namespace {

using namespace modelcmd;
using render::OrbitCamera;
using render::Vec3;

constexpr f32 kPi = 3.14159265358979f;
constexpr f32 kDeg = kPi / 180.0f;
constexpr u32 kMaxSide = 4096;         // of one view
constexpr u64 kMaxPixels = 64u << 20;  // of all views of one command
constexpr usize kMaxIcons = 2048;      // models per command
constexpr u32 kIconDoc = 0x8000'0000u; // mesh cache keys of models that are not open

f32 to_linear(u8 v) {
    const f32 c = static_cast<f32>(v) / 255.0f;
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}
u8 to_srgb(f32 c) {
    const f32 v = c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    return static_cast<u8>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f);
}

// Averages k x k samples per pixel, in linear light and weighted by coverage.
void reduce(const std::vector<u8>& src, u32 width, u32 height, u32 k, std::vector<u8>* out) {
    f32 linear[256];
    for (u32 i = 0; i < 256; ++i) {
        linear[i] = to_linear(static_cast<u8>(i));
    }
    out->resize(usize{width} * height * 4);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            f32 c[3] = {}, a = 0;
            for (u32 sy = 0; sy < k; ++sy) {
                const u8* p = src.data() + (usize{y * k + sy} * width * k + usize{x} * k) * 4;
                for (u32 sx = 0; sx < k; ++sx, p += 4) {
                    const f32 w = static_cast<f32>(p[3]) / 255.0f;
                    for (usize i = 0; i < 3; ++i) {
                        c[i] += linear[p[i]] * w;
                    }
                    a += w;
                }
            }
            u8* d = out->data() + (usize{y} * width + x) * 4;
            for (usize i = 0; i < 3; ++i) {
                d[i] = a > 0 ? to_srgb(c[i] / a) : u8{0};
            }
            d[3] = static_cast<u8>(a / static_cast<f32>(k * k) * 255.0f + 0.5f);
        }
    }
}

void png_append(void* ctx, void* data, int size) {
    static_cast<std::string*>(ctx)->append(static_cast<const char*>(data), static_cast<usize>(size));
}
bool write_png(std::string_view path, const std::vector<u8>& rgba, u32 w, u32 h, usize* bytes,
               std::string* error) {
    std::string png;
    if (!stbi_write_png_to_func(png_append, &png, static_cast<int>(w), static_cast<int>(h), 4, rgba.data(),
                                static_cast<int>(w * 4))) {
        *error = "PNG encoding failed";
        return false;
    }
    *bytes = png.size();
    return platform::file_write_atomic(path, png, error);
}

struct Look { // parameters shared by view.render and model.icons
    render::Lighting light{render::Shading::Studio};
    bool ao = true, transparent = false, sky = true;
    u32 width = 512, height = 512, samples = 2;
    OrbitCamera camera;
    f32 background[2][3] = {{0.27f, 0.29f, 0.33f}, {0.16f, 0.17f, 0.19f}}; // top, bottom (sRGB)
};

bool get_look(yyjson_val* p, Look* l, std::string* error) {
    u64 samples = 2;
    std::string_view view = "three_quarter", background;
    f32 yaw = 0, pitch = 0;
    if (!viewcmd::get_lighting(p, &l->light, error) || !params::get_bool(p, "ao", true, &l->ao, error) ||
        !params::get_bool(p, "transparent", l->transparent, &l->transparent, error) ||
        !params::get_u64(p, "samples", 2, 1, 4, &samples, error) ||
        !params::get_str(p, "view", &view, error, false) ||
        !params::get_bool(p, "ortho", false, &l->camera.ortho, error) ||
        !params::get_str(p, "background", &background, error, false))
        return false;
    l->samples = static_cast<u32>(samples);
    OrbitCamera::View v;
    bool opposite = false;
    if (!OrbitCamera::parse_view(std::string(view).c_str(), &v, &opposite)) {
        *error = "'view' must be front, back, right, left, top, bottom, three_quarter or three_quarter_back";
        return false;
    }
    l->camera.set_view(v, opposite);
    if (!get_f32(p, "yaw", l->camera.yaw / kDeg, -3600, 3600, &yaw, error) ||
        !get_f32(p, "pitch", l->camera.pitch / kDeg, -89.9f, 89.9f, &pitch, error))
        return false;
    if (params::get(p, "yaw"))
        l->camera.yaw = yaw * kDeg;
    if (params::get(p, "pitch"))
        l->camera.pitch = pitch * kDeg;
    if (!background.empty()) {
        l->sky = false;
        u8 r, g, b, a;
        if (!model::parse_hex_color(background, &r, &g, &b, &a)) {
            *error = "'background' must be \"#rrggbb\"";
            return false;
        }
        for (auto& side : l->background) {
            side[0] = static_cast<f32>(r) / 255.0f;
            side[1] = static_cast<f32>(g) / 255.0f;
            side[2] = static_cast<f32>(b) / 255.0f;
        }
    }
    return true;
}

// One moment of a model: at rest, or a frame of a clip.
struct Moment {
    std::vector<render::PartInstance> instances;
};
Moment moment_of(const Model& m, const model::Clip* clip, f32 frame) {
    Moment r;
    model::Pose pose;
    if (clip) {
        model::apply_clip(*clip, frame, &pose);
    }
    model_instances(m, clip ? &pose : nullptr, clip, frame, &r.instances);
    return r;
}

// Corners of the shown parts' boxes, posed.
void add_corners(const Model& m, const Moment& moment, std::vector<Vec3>* out) {
    for (const render::PartInstance& in : moment.instances) {
        const Part* part = m.find_part(in.part);
        const IBox b = part ? part->shown().bounds() : IBox::none();
        if (b.empty()) {
            continue;
        }
        const IVec3 lo = b.min + part->offset, hi = b.max + part->offset + IVec3{1, 1, 1};
        for (u32 c = 0; c < 8; ++c) {
            const model::Vec3 p = in.transform.point({static_cast<f32>((c & 1) != 0 ? hi.x : lo.x),
                                                      static_cast<f32>((c & 2) != 0 ? hi.y : lo.y),
                                                      static_cast<f32>((c & 4) != 0 ? hi.z : lo.z)});
            out->push_back({p[0], p[1], p[2]});
        }
    }
}

// Moves the camera so that every point fits; a single view is also centred on what it shows.
void fit(OrbitCamera* cam, const std::vector<Vec3>& points, f32 aspect, bool centre) {
    if (points.empty()) {
        cam->frame({-8, 0, -8}, {8, 16, 8});
        return;
    }
    Vec3 lo = points[0], hi = points[0];
    for (const Vec3& p : points) {
        lo = {std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z)};
        hi = {std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z)};
    }
    cam->target = (lo + hi) * 0.5f;
    const Vec3 f = cam->forward();
    const Vec3 up{-std::sin(cam->yaw) * std::sin(cam->pitch), std::cos(cam->pitch),
                  -std::cos(cam->yaw) * std::sin(cam->pitch)};
    const Vec3 right = render::cross(f, up);
    const f32 t = std::tan(cam->fov_y * 0.5f);
    constexpr f32 kMargin = 1.06f;
    for (int pass = 0; pass < 3; ++pass) { // perspective: the centre depends on the distance
        f32 distance = 0.5f;
        for (const Vec3& p : points) {
            const Vec3 q = p - cam->target;
            const f32 near = cam->ortho ? 0.0f : -render::dot(q, f);
            const f32 need = std::max(std::abs(render::dot(q, up)), std::abs(render::dot(q, right)) / aspect);
            distance = std::max(distance, need * kMargin / t + near);
        }
        cam->distance = distance;
        if (!centre) {
            break;
        }
        f32 x[2] = {1e9f, -1e9f}, y[2] = {1e9f, -1e9f};
        for (const Vec3& p : points) {
            const Vec3 q = p - cam->target;
            const f32 depth = cam->ortho ? distance : std::max(0.1f, distance + render::dot(q, f));
            const f32 px = render::dot(q, right) / depth, py = render::dot(q, up) / depth;
            x[0] = std::min(x[0], px), x[1] = std::max(x[1], px);
            y[0] = std::min(y[0], py), y[1] = std::max(y[1], py);
        }
        if (pass < 2) {
            cam->target = cam->target + right * ((x[0] + x[1]) * 0.5f * distance) +
                          up * ((y[0] + y[1]) * 0.5f * distance);
        }
    }
}

render::Scene scene_of(Model& m, u32 doc, const Look& l) {
    render::Scene s;
    s.model = &m;
    s.doc = doc;
    s.grid = false;
    s.ao = l.ao;
    s.light = l.light;
    s.transparent = l.transparent;
    s.sky = l.sky;
    std::memcpy(s.background_top, l.background[0], sizeof(l.background[0]));
    std::memcpy(s.background_bottom, l.background[1], sizeof(l.background[1]));
    return s;
}

bool draw(render::Renderer& r, render::Scene& s, const Look& l, std::vector<u8>* rgba, std::string* error) {
    const u32 k = std::max(1u, std::min(l.samples, 8192u / std::max(l.width, l.height)));
    std::vector<u8> big;
    std::vector<u8>* target = k == 1 ? rgba : &big;
    do { // a big model is meshed over several frames
        if (!r.render_offscreen(s, l.width * k, l.height * k, target, error)) {
            return false;
        }
    } while (r.stats().mesh.pending != 0 && r.stats().mesh.meshed != 0);
    if (k != 1) {
        reduce(big, l.width, l.height, k, rgba);
    }
    return true;
}

// ---- view.render ----

VfResult view_render(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model",  "path",        "width",      "height",  "view",    "yaw",
                        "pitch",  "ortho",       "shading",    "sun",     "shadows", "glow",
                        "ao",     "transparent", "background", "samples", "clip",    "frame",
                        "frames", "views",       "turntable",  "fps"},
                    error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    std::string_view path;
    Look look;
    u64 w = 512, h = 512, views = 1, frames = 0;
    bool turntable = false;
    f32 frame = 0, fps = 0;
    if (!params::get_str(p, "path", &path, error, true) || !get_look(p, &look, error) ||
        !params::get_u64(p, "width", 512, 16, kMaxSide, &w, error) ||
        !params::get_u64(p, "height", w, 16, kMaxSide, &h, error) ||
        !params::get_u64(p, "views", 1, 1, 64, &views, error) ||
        !params::get_u64(p, "frames", 0, 1, 1024, &frames, error) ||
        !params::get_bool(p, "turntable", false, &turntable, error) ||
        !get_f32(p, "frame", 0, 0, static_cast<f32>(model::kMaxFrame), &frame, error) ||
        !get_f32(p, "fps", 0, 1, 50, &fps, error))
        return VF_ERR_INVALID_ARG;
    const bool gif = path.size() > 4 && path.substr(path.size() - 4) == ".gif";
    if (!gif && (path.size() < 5 || path.substr(path.size() - 4) != ".png")) {
        *error = "'path' must end with .png (a picture, or a sprite sheet with views or frames) or .gif";
        return VF_ERR_INVALID_ARG;
    }
    const model::Clip* clip = nullptr;
    if (yyjson_val* v = params::get(p, "clip")) {
        const model::Rig& rig = d->model.rig;
        clip = yyjson_is_uint(v)  ? rig.find_clip(static_cast<u32>(yyjson_get_uint(v)))
               : yyjson_is_str(v) ? rig.find_clip(std::string_view(yyjson_get_str(v), yyjson_get_len(v)))
                                  : nullptr;
        if (!clip) {
            *error = "no such clip (see model.clip.list)";
            return VF_ERR_NOT_FOUND;
        }
    }
    if (gif && !clip && !params::get(p, "turntable")) {
        turntable = true; // nothing else moves
    }
    if ((gif && (views != 1 || (!clip && !turntable) || params::get(p, "frame"))) ||
        (!gif && (turntable || params::get(p, "fps") || (frames > 1 && !clip)))) {
        *error =
            gif ? "a .gif needs 'clip' and/or turntable=true, and takes no 'views' or 'frame'"
                : "a .png takes 'views' (directions) and, with 'clip', 'frame' or 'frames'; turntable and "
                  "fps are for .gif";
        return VF_ERR_INVALID_ARG;
    }
    look.width = static_cast<u32>(w);
    look.height = static_cast<u32>(h);
    if (gif && !params::get(p, "background") && !look.transparent) {
        std::memcpy(look.background[0], look.background[1],
                    sizeof(look.background[0])); // no gradient: 255 colours
    }

    // The shots: the camera's turn and the frame of the clip for each.
    struct Shot {
        f32 turn = 0, frame = 0;
        u32 delay = 0;
    };
    std::vector<Shot> shots;
    const f32 length = clip ? static_cast<f32>(clip->length) : 0.0f;
    const bool loops = clip && clip->loop != model::Loop::Once;
    if (gif) {
        const f32 rate = fps > 0 ? fps : clip ? std::min(clip->fps, 50.0f) : 24.0f;
        const f64 seconds = !clip ? 0.0
                                  : static_cast<f64>(length) / static_cast<f64>(clip->fps) *
                                        (clip->loop == model::Loop::PingPong ? 2.0 : 1.0);
        // A clip plays once through; a turn takes two seconds, or as long as the clip.
        const f64 total = clip ? std::max(seconds, 1.0 / static_cast<f64>(rate)) : 2.0;
        const u64 count = frames != 0
                              ? frames
                              : static_cast<u64>(std::max(1.0, std::round(total * static_cast<f64>(rate)))) +
                                    (clip && !loops ? 1 : 0);
        if (count > 1024) {
            *error = std::format("{} frames: a GIF holds at most 1024, lower 'fps' or give 'frames'", count);
            return VF_ERR_INVALID_ARG;
        }
        for (u64 i = 0; i < count; ++i) {
            Shot s;
            const f64 at = frames != 0 && clip
                               ? seconds * static_cast<f64>(i) /
                                     static_cast<f64>(loops ? count : std::max<u64>(1, count - 1))
                               : static_cast<f64>(i) / static_cast<f64>(rate);
            s.frame = clip ? model::clip_frame(*clip, at) : 0.0f;
            s.turn = turntable ? 2.0f * kPi * static_cast<f32>(i) / static_cast<f32>(count) : 0.0f;
            // Hundredths of a second, without drifting from the real speed.
            const f64 step = 100.0 / static_cast<f64>(rate);
            s.delay = std::max(2u, static_cast<u32>(std::round(step * static_cast<f64>(i + 1)) -
                                                    std::round(step * static_cast<f64>(i))));
            shots.push_back(s);
        }
    } else {
        const u64 cols = std::max<u64>(1, frames);
        for (u64 v = 0; v < views; ++v) {
            for (u64 i = 0; i < cols; ++i) {
                Shot s;
                s.turn = 2.0f * kPi * static_cast<f32>(v) / static_cast<f32>(views);
                s.frame = frames == 0 ? frame
                                      : length * static_cast<f32>(i) /
                                            static_cast<f32>(loops ? cols : std::max<u64>(1, cols - 1));
                shots.push_back(s);
            }
        }
    }
    const u64 pixels = w * h * shots.size();
    if (pixels > kMaxPixels) {
        *error = std::format(
            "{} views of {}x{} are {} million pixels, the limit is {}: make them smaller or fewer",
            shots.size(), w, h, pixels >> 20, kMaxPixels >> 20);
        return VF_ERR_INVALID_ARG;
    }

    render::Renderer* r = viewcmd::get_renderer(e, error);
    if (!r)
        return VF_ERR_NOT_IMPLEMENTED;
    refresh(e, *d);
    // One scale for all shots, so the model does not jump between them.
    std::vector<Moment> moments;
    std::vector<Vec3> points;
    for (const Shot& s : shots) {
        moments.push_back(moment_of(d->model, clip, s.frame));
        add_corners(d->model, moments.back(), &points);
    }
    const f32 aspect = static_cast<f32>(w) / static_cast<f32>(h);
    std::vector<OrbitCamera> cams;
    f32 distance = 0;
    const bool turns = turntable || views > 1;
    for (const Shot& s : shots) {
        OrbitCamera cam = look.camera;
        if (cams.empty() || turns) {
            cam.yaw += s.turn;
            fit(&cam, points, aspect, !turns);
        } else {
            cam = cams.back();
        }
        distance = std::max(distance, cam.distance);
        cams.push_back(cam);
    }

    const u32 cols = gif ? 1 : static_cast<u32>(shots.size() / views),
              rows = gif ? 1 : static_cast<u32>(views);
    std::vector<render::GifFrame> film;
    std::vector<u8> sheet(gif ? 0 : pixels * 4), tile;
    render::Scene scene = scene_of(d->model, d->id, look);
    for (usize i = 0; i < shots.size(); ++i) {
        scene.camera = cams[i];
        scene.camera.distance = distance;
        scene.instances = moments[i].instances;
        apply_game_look(e, &scene);
        if (!draw(*r, scene, look, &tile, error))
            return VF_ERR_UNKNOWN;
        if (gif) {
            film.push_back({std::move(tile), shots[i].delay});
            continue;
        }
        const usize ox = (i % cols) * w, oy = (i / cols) * h;
        for (usize y = 0; y < h; ++y) {
            std::memcpy(sheet.data() + ((oy + y) * w * cols + ox) * 4, tile.data() + y * w * 4, w * 4);
        }
    }
    usize bytes = 0;
    if (gif) {
        const std::string data =
            render::encode_gif(film, look.width, look.height, look.transparent, !clip || loops);
        bytes = data.size();
        if (!platform::file_write_atomic(path, data, error))
            return VF_ERR_UNKNOWN;
    } else if (!write_png(path, sheet, look.width * cols, look.height * rows, &bytes, error)) {
        return VF_ERR_UNKNOWN;
    }
    out.begin_object();
    out.key("path");
    out.string(path);
    out.key("width");
    out.u64(w * cols);
    out.key("height");
    out.u64(h * rows);
    out.key("shots");
    out.u64(shots.size());
    if (!gif) {
        out.key("columns"); // frames of the clip
        out.u64(cols);
        out.key("rows"); // directions, turning by equal steps
        out.u64(rows);
    }
    out.key("bytes");
    out.u64(bytes);
    out.end_object();
    return VF_OK;
}

// ---- model.icons ----

VfResult model_icons(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p,
                    {"folder", "out", "size", "view", "yaw", "pitch", "ortho", "shading", "sun", "shadows",
                     "glow", "ao", "transparent", "background", "samples"},
                    error))
        return VF_ERR_INVALID_ARG;
    std::string_view folder, target;
    Look look;
    look.transparent = !params::get(p, "background");
    look.light.shadows = true;
    u64 size = 128;
    if (!params::get_str(p, "folder", &folder, error, true) ||
        !params::get_str(p, "out", &target, error, false) || !get_look(p, &look, error) ||
        !params::get_u64(p, "size", 128, 16, 1024, &size, error))
        return VF_ERR_INVALID_ARG;
    look.width = look.height = static_cast<u32>(size);
    if (!params::get(p, "samples"))
        look.samples = 4;
    std::string dir(folder);
    while (dir.size() > 1 && (dir.back() == '/' || dir.back() == '\\')) {
        dir.pop_back();
    }
    const std::string to = target.empty() ? dir + "/icons" : std::string(target);
    std::vector<std::string> names = platform::dir_list(dir);
    std::erase_if(names, [](const std::string& n) { return !model::is_model_path(n); });
    std::sort(names.begin(), names.end());
    if (names.empty()) {
        *error = std::format("no {} files in '{}'", model::kModelExt, dir);
        return VF_ERR_NOT_FOUND;
    }
    if (names.size() > kMaxIcons) {
        *error = std::format("{} models in '{}': at most {} per call", names.size(), dir, kMaxIcons);
        return VF_ERR_INVALID_ARG;
    }
    render::Renderer* r = viewcmd::get_renderer(e, error);
    if (!r)
        return VF_ERR_NOT_IMPLEMENTED;
    if (!platform::dir_create_all(to)) {
        *error = std::format("cannot create the folder '{}'", to);
        return VF_ERR_UNKNOWN;
    }
    out.begin_object();
    out.key("folder");
    out.string(to);
    out.key("size");
    out.u64(size);
    out.key("icons");
    out.begin_array();
    struct Failed {
        std::string file, why;
    };
    std::vector<Failed> failed; // a broken model does not stop the others
    u64 count = 0;
    std::vector<u8> rgba;
    for (usize i = 0; i < names.size(); ++i) {
        Model m;
        u32 active = 0;
        std::string why;
        usize bytes = 0;
        const std::string icon =
            std::format("{}/{}.png", to, names[i].substr(0, names[i].size() - model::kModelExt.size()));
        bool ok = model::load_model(dir + "/" + names[i], &m, &active, &why);
        if (ok) {
            model::evaluate(m, &e.jobs);
            render::Scene scene = scene_of(m, kIconDoc + static_cast<u32>(i), look);
            const Moment rest = moment_of(m, nullptr, 0);
            scene.instances = rest.instances;
            std::vector<Vec3> points;
            add_corners(m, rest, &points);
            scene.camera = look.camera;
            fit(&scene.camera, points, 1.0f, true);
            ok = draw(*r, scene, look, &rgba, &why) &&
                 write_png(icon, rgba, look.width, look.height, &bytes, &why);
        }
        if (ok) {
            out.string(icon);
            ++count;
        } else {
            failed.push_back({names[i], why});
        }
    }
    out.end_array();
    out.key("count");
    out.u64(count);
    out.key("failed");
    out.begin_array();
    for (const Failed& f : failed) {
        out.begin_object();
        out.key("file");
        out.string(f.file);
        out.key("error");
        out.string(f.why);
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

} // namespace

bool viewcmd::render_icon(render::Renderer& r, model::Model& m, u32 side, std::vector<u8>* rgba,
                          std::string* error) {
    Look look;
    look.transparent = true;
    look.light.shadows = false; // a small picture: the shape must read, not the light
    look.width = look.height = side;
    look.samples = 3;
    look.camera.ortho = true;
    look.camera.set_view(OrbitCamera::View::ThreeQuarter, false);
    // A key of its own every time: another model may have had it before.
    render::Scene scene = scene_of(m, kIconDoc + 0x1000'0000u + static_cast<u32>(r.stats().frames), look);
    const Moment rest = moment_of(m, nullptr, 0);
    scene.instances = rest.instances;
    std::vector<Vec3> points;
    add_corners(m, rest, &points);
    scene.camera = look.camera;
    fit(&scene.camera, points, 1.0f, true);
    return draw(r, scene, look, rgba, error);
}

namespace {

// ---- model.check ----

VfResult model_check(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    refresh(e, *d);
    const std::vector<model::Overlap> found = model::find_overlaps(d->model);
    out.begin_object();
    out.key("ok");
    out.boolean(found.empty());
    out.key("overlaps");
    out.begin_array();
    for (const model::Overlap& o : found) {
        out.begin_object();
        out.key("parts");
        out.begin_array();
        out.string(d->model.find_part(o.a)->name);
        out.string(d->model.find_part(o.b)->name);
        out.end_array();
        out.key("voxels");
        out.u64(o.voxels);
        out.key("sample");
        write_vec3(out, o.sample);
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

} // namespace

#define VF_V_LOOK                                                                                                                                                                                                                                                    \
    R"j("view":{"type":"string","enum":["front","back","right","left","top","bottom","three_quarter","three_quarter_back"],"default":"three_quarter"},"yaw":{"type":"number"},"pitch":{"type":"number"},"ortho":{"type":"boolean","default":false},)j" VF_V_LIGHTING \
    R"j(,"ao":{"type":"boolean","default":true},"transparent":{"type":"boolean"},"background":{"type":"string","description":"#rrggbb"},"samples":{"type":"integer","minimum":1,"maximum":4,"description":"smooth edges: samples per pixel side"})j"

void register_render_commands(VfEngine& e) {
    constexpr u32 kAi = VF_CMD_FLAG_AI_EXPOSED;
    const NativeCommandDesc list[] = {
        {"view.render", CmdKind::Query, kAi,
         "Renders a model to a file with materials and light (shading default studio), fitted to the "
         "picture. "
         ".png: one picture; `views` directions around the model and `frames` moments of `clip` make a "
         "sprite "
         "sheet (a row per direction, a column per frame, one scale). .gif: plays `clip` (at its speed, or "
         "`frames` in total) and/or turns the model (turntable; the default without a clip). `yaw` and "
         "`pitch` "
         "(degrees) replace those of `view`. The viewport does not change; view.screenshot shows the "
         "viewport "
         "itself.",
         R"({"type":"object","properties":{)" VF_M_MODEL
         R"(,"path":{"type":"string"},"width":{"type":"integer","minimum":16,"maximum":4096,"default":512},"height":{"type":"integer","minimum":16,"maximum":4096,"description":"default: width"},)" VF_V_LOOK
         R"(,"clip":{"type":["integer","string"]},"frame":{"type":"number","minimum":0},"frames":{"type":"integer","minimum":1,"maximum":1024},"views":{"type":"integer","minimum":1,"maximum":64,"default":1},"turntable":{"type":"boolean"},"fps":{"type":"number","minimum":1,"maximum":50}},"required":["path"],"additionalProperties":false})",
         view_render},
        {"model.icons", CmdKind::Query, kAi,
         "Icons of every model file (.vfmodel.toml) of a folder, <out>/<name>.png (out default: "
         "<folder>/icons), "
         "each model at rest, fitted, by default in studio light without a background. Broken files are "
         "listed "
         "in `failed`, the others are still drawn.",
         R"({"type":"object","properties":{"folder":{"type":"string"},"out":{"type":"string"},"size":{"type":"integer","minimum":16,"maximum":1024,"default":128},)" VF_V_LOOK
         R"(},"required":["folder"],"additionalProperties":false})",
         model_icons},
        {"model.check", CmdKind::Query, kAi,
         "Looks for mistakes that are hard to see: `overlaps` are parts showing different colours on the "
         "same "
         "visible face, which flickers (move the voxels into one part, or carve one of them). Hidden "
         "overlaps "
         "(joints) and parts never shown together are fine.",
         R"({"type":"object","properties":{)" VF_M_MODEL R"(},"additionalProperties":false})", model_check},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
