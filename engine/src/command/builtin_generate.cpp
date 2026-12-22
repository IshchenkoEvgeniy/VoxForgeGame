// Sculpt brushes, generators and procedural colouring of models (phase 3 E3.2): model.sculpt,
// model.lathe, model.tube, model.image, model.gradient, model.color_noise.
#include "command/model_common.h"
#include "model/generate.h"
#include "model/sculpt.h"
#include "platform/platform.h"

#include <cmath>

namespace vf {
namespace {

using namespace modelcmd;
using model::CurvePoint;
using model::Point3;

constexpr u64 kMaxWork = 1ull << 27; // voxels one command may visit
constexpr usize kMaxPoints = 4096;
constexpr f32 kCoordF = static_cast<f32>(model::kModelCoordLimit) - 1.0f;

bool in_model(const IBox& b, const char* what, std::string* error) {
    constexpr i32 kLo = -model::kModelCoordLimit, kHi = model::kModelCoordLimit - 1;
    if (b.min.x < kLo || b.min.y < kLo || b.min.z < kLo || b.max.x > kHi || b.max.y > kHi || b.max.z > kHi) {
        *error = std::format("{}: the result leaves the coordinate range ±{}", what, model::kModelCoordLimit);
        return false;
    }
    return true;
}

bool floats_from(yyjson_val* v, usize count, f32* out) {
    if (!v || !yyjson_is_arr(v) || yyjson_arr_size(v) != count) {
        return false;
    }
    for (usize i = 0; i < count; ++i) {
        yyjson_val* x = yyjson_arr_get(v, i);
        if (!yyjson_is_num(x) || !(std::abs(yyjson_get_num(x)) <= static_cast<f64>(kCoordF))) {
            return false;
        }
        out[i] = static_cast<f32>(yyjson_get_num(x));
    }
    return true;
}

bool get_point(yyjson_val* p, const char* key, Point3* out, bool* given, std::string* error) {
    yyjson_val* v = params::get(p, key);
    *given = v != nullptr;
    if (v && !floats_from(v, 3, &out->x)) {
        *error = std::format("'{}' must be [x, y, z]", key);
        return false;
    }
    return true;
}

bool get_i32(yyjson_val* p, const char* key, i32 def, i32 lo, i32 hi, i32* out, std::string* error) {
    yyjson_val* v = params::get(p, key);
    if (!v) {
        *out = def;
        return true;
    }
    if (!parse_i32(v, lo, hi, out)) {
        *error = std::format("'{}' must be an integer in {}..{}", key, lo, hi);
        return false;
    }
    return true;
}

bool check_points(yyjson_val* v, const char* key, usize min, std::string* error) {
    if (!v || !yyjson_is_arr(v) || yyjson_arr_size(v) < min || yyjson_arr_size(v) > kMaxPoints) {
        *error = std::format("'{}' must be an array of {}..{} points", key, min, kMaxPoints);
        return false;
    }
    return true;
}

bool too_much(u64 work, const char* what, std::string* error) {
    if (work <= kMaxWork) {
        return false;
    }
    *error = std::format("{}: {} voxels to visit, the limit is {}: split it", what, work, kMaxWork);
    return true;
}

VfResult model_sculpt(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(
            p, {"model", "part", "brush", "points", "radius", "strength", "color", "normal", "first_dab"},
            error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_edit_part(*d, p, error);
    if (!part)
        return VF_ERR_INVALID_ARG;
    model::SculptDesc desc;
    std::string_view brush = "draw";
    u64 first_dab = 0;
    if (!params::get_str(p, "brush", &brush, error, false) ||
        !get_f32(p, "radius", 6.0f, 1.0f, model::kMaxSculptRadius, &desc.radius, error) ||
        !get_f32(p, "strength", 1.0f, -model::kMaxSculptStrength, model::kMaxSculptStrength, &desc.strength,
                 error) ||
        !params::get_u64(p, "first_dab", 0, 0, 0xFFFFFFFFull, &first_dab, error))
        return VF_ERR_INVALID_ARG;
    desc.first_dab = static_cast<u32>(first_dab);
    if (!model::parse_sculpt_brush(brush, &desc.brush)) {
        *error = std::format("'brush' must be one of {}", model::kSculptBrushNames);
        return VF_ERR_INVALID_ARG;
    }
    if (yyjson_val* n = params::get(p, "normal")) {
        f32 v[3];
        const bool ok = floats_from(n, 3, v);
        const f32 len = ok ? std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]) : 0.0f;
        if (len < 1e-6f) {
            *error = "'normal' must be a direction [x, y, z] of non-zero length";
            return VF_ERR_INVALID_ARG;
        }
        desc.has_normal = true;
        for (i32 i = 0; i < 3; ++i) {
            desc.normal[i] = v[i] / len;
        }
    }
    yyjson_val* pts = params::get(p, "points");
    if (!check_points(pts, "points", desc.brush == model::SculptBrush::Grab ? 2 : 1, error))
        return VF_ERR_INVALID_ARG;
    std::vector<IVec3> points;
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
    // Each dab reads its box with a margin: bound the sum before building the list of dabs.
    u64 work = 0;
    IBox all;
    if (desc.brush == model::SculptBrush::Grab) {
        all = model::sculpt_box(points.front(), points.back(), desc.radius);
        const IVec3 s = all.size();
        const u64 side = static_cast<u64>(std::max({s.x, s.y, s.z})) * 3;
        work = side > 4096 ? kMaxWork + 1 : side * side * side / 8;
    } else {
        const u64 side =
            2 * static_cast<u64>(std::ceil(desc.radius) + std::ceil(std::abs(desc.strength))) + 7;
        f64 dabs = 1;
        for (usize i = 0; i < points.size(); ++i) {
            all.extend(model::sculpt_box(points[i], points[i], desc.radius));
            if (i > 0) {
                const IVec3 v = points[i] - points[i - 1];
                const f64 x = v.x, y = v.y, z = v.z;
                dabs +=
                    1 + std::sqrt(x * x + y * y + z * z) / std::max(1.0, static_cast<f64>(desc.radius) * 0.5);
            }
        }
        work = static_cast<u64>(std::min(dabs, 1e9)) * side * side * side;
    }
    if (!in_model(all, "sculpt", error) || too_much(work, "sculpt", error) ||
        !get_color(*d, p, "color", &desc.color, error, false))
        return VF_ERR_INVALID_ARG;
    write_edit(out, *d, *part, model::sculpt_stroke(part->volume, points.data(), points.size(), desc));
    return VF_OK;
}

bool get_curve(yyjson_val* p, bool* smooth, std::string* error) {
    std::string_view s = "line";
    if (!params::get_str(p, "curve", &s, error, false))
        return false;
    if (s != "line" && s != "smooth") {
        *error = "'curve' must be \"line\" or \"smooth\"";
        return false;
    }
    *smooth = s == "smooth";
    return true;
}

VfResult model_lathe(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "profile", "at", "axis", "curve", "closed", "even", "color", "mode"},
                    error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_edit_part(*d, p, error);
    if (!part)
        return VF_ERR_INVALID_ARG;
    model::LatheDesc desc;
    yyjson_val* pts = params::get(p, "profile");
    if (!check_points(pts, "profile", 2, error) || !get_vec3(p, "at", &desc.at, error, false) ||
        !get_axis(p, "axis", 1, &desc.axis, error) || !get_curve(p, &desc.smooth, error) ||
        !params::get_bool(p, "closed", false, &desc.closed, error) ||
        !params::get_bool(p, "even", false, &desc.even, error))
        return VF_ERR_INVALID_ARG;
    usize idx = 0, max = 0;
    yyjson_val* it = nullptr;
    yyjson_arr_foreach(pts, idx, max, it) {
        f32 v[2];
        if (!floats_from(it, 2, v) || v[0] < 0) {
            *error = std::format("profile[{}] must be [radius, height] with radius >= 0", idx);
            return VF_ERR_INVALID_ARG;
        }
        desc.profile.push_back({{v[0], v[1], 0}, 0});
    }
    const IBox box = model::lathe_box(desc);
    if (box.empty()) {
        *error = "the profile has no height: give points at different heights";
        return VF_ERR_INVALID_ARG;
    }
    EditMode mode;
    u16 color;
    if (!in_model(box, "lathe", error) || !check_volume(box, kMaxWork, "lathe", error) ||
        !get_mode_color(*d, p, &mode, &color, error))
        return VF_ERR_INVALID_ARG;
    write_edit(out, *d, *part, model::lathe(part->volume, desc, mode, color));
    return VF_OK;
}

VfResult model_tube(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"model", "part", "points", "radius", "curve", "closed", "color", "mode"}, error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_edit_part(*d, p, error);
    if (!part)
        return VF_ERR_INVALID_ARG;
    yyjson_val* pts = params::get(p, "points");
    f32 radius = 1.0f;
    bool smooth = false, closed = false;
    if (!check_points(pts, "points", 2, error) || !get_f32(p, "radius", 1.0f, 0.0f, 256.0f, &radius, error) ||
        !get_curve(p, &smooth, error) || !params::get_bool(p, "closed", false, &closed, error))
        return VF_ERR_INVALID_ARG;
    std::vector<CurvePoint> points;
    usize idx = 0, max = 0;
    yyjson_val* it = nullptr;
    yyjson_arr_foreach(pts, idx, max, it) {
        f32 v[4] = {0, 0, 0, radius};
        if ((!floats_from(it, 3, v) && !floats_from(it, 4, v)) || v[3] < 0 || v[3] > 256.0f) {
            *error = std::format("points[{}] must be [x, y, z] or [x, y, z, radius], radius 0..256", idx);
            return VF_ERR_INVALID_ARG;
        }
        points.push_back({{v[0], v[1], v[2]}, v[3]});
    }
    std::vector<CurvePoint> samples;
    model::sample_curve(points, smooth, closed, 1.0f, &samples);
    IBox box;
    for (const CurvePoint& c : samples) {
        const i32 r = static_cast<i32>(std::ceil(c.r)) + 1;
        const IVec3 v{static_cast<i32>(std::floor(c.p.x)), static_cast<i32>(std::floor(c.p.y)),
                      static_cast<i32>(std::floor(c.p.z))};
        box.extend(IBox{v - IVec3{r, r, r}, v + IVec3{r + 1, r + 1, r + 1}});
    }
    EditMode mode;
    u16 color;
    if (!in_model(box, "tube", error) || too_much(model::tube_work(samples), "tube", error) ||
        !get_mode_color(*d, p, &mode, &color, error))
        return VF_ERR_INVALID_ARG;
    write_edit(out, *d, *part, model::tube(part->volume, samples, mode, color));
    return VF_OK;
}

VfResult model_image(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p,
                    {"model", "part", "path", "as", "at", "axis", "depth", "layers", "width", "colors",
                     "color", "mode"},
                    error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_edit_part(*d, p, error);
    if (!part)
        return VF_ERR_INVALID_ARG;
    std::string_view path, as = "flat", mode_name = "add";
    model::ImageDesc desc;
    i32 width = 0, colors = 0;
    if (!params::get_str(p, "path", &path, error, true) || !params::get_str(p, "as", &as, error, false) ||
        !params::get_str(p, "mode", &mode_name, error, false))
        return VF_ERR_INVALID_ARG;
    if (as == "flat") {
        desc.as = model::ImageAs::Flat;
    } else if (as == "height") {
        desc.as = model::ImageAs::Height;
    } else if (as == "layers") {
        desc.as = model::ImageAs::Layers;
    } else {
        *error = "'as' must be \"flat\", \"height\" or \"layers\"";
        return VF_ERR_INVALID_ARG;
    }
    EditMode mode;
    if (!model::parse_edit_mode(mode_name, &mode)) {
        *error = "'mode' must be \"add\", \"remove\" or \"paint\"";
        return VF_ERR_INVALID_ARG;
    }
    const bool flat = desc.as == model::ImageAs::Flat;
    if (!get_vec3(p, "at", &desc.at, error, false) || !get_axis(p, "axis", flat ? 2 : 1, &desc.axis, error) ||
        !get_i32(p, "depth", flat ? 1 : 16, 1, 1024, &desc.depth, error) ||
        !get_i32(p, "layers", 1, 1, 1024, &desc.layers, error) ||
        !get_i32(p, "width", 0, 0, 2048, &width, error) || !get_i32(p, "colors", 32, 0, 1024, &colors, error))
        return VF_ERR_INVALID_ARG;
    const std::string abs = platform::path_absolute(path);
    model::Image img;
    if (!model::load_image(abs, &img, error))
        return platform::file_exists(abs) ? VF_ERR_VALIDATION : VF_ERR_NOT_FOUND;
    if (desc.as == model::ImageAs::Layers && img.height % desc.layers != 0) {
        *error = std::format("the picture is {} pixels high, that does not divide into {} equal layers",
                             img.height, desc.layers);
        return VF_ERR_INVALID_ARG;
    }
    if (width > 0 && width != img.width) {
        const i32 frames = desc.as == model::ImageAs::Layers ? desc.layers : 1;
        const i64 frame_h = img.height / frames;
        const i64 h = std::max<i64>(1, (frame_h * width + img.width / 2) / img.width) * frames;
        if (h > model::kMaxImageSide) {
            *error = std::format("scaled to width {} the picture is {} pixels high, the limit is {}", width,
                                 h, model::kMaxImageSide);
            return VF_ERR_INVALID_ARG;
        }
        img = model::resize_image(img, width, static_cast<i32>(h));
    }
    const IBox box = model::image_box(img, desc);
    if (!in_model(box, "image", error) || !check_volume(box, kMaxWork, "image", error))
        return VF_ERR_INVALID_ARG;
    std::vector<u16> pixels;
    if (params::get(p, "color")) { // one colour for the whole shape
        u16 color = 0;
        if (!get_color(*d, p, "color", &color, error, true))
            return VF_ERR_INVALID_ARG;
        pixels.reserve(img.pixels.size());
        for (const u32 px : img.pixels) {
            pixels.push_back(px >> 24 >= 128 ? color : u16{0});
        }
    } else if (!model::quantize_to_palette(d->model, img.pixels, static_cast<u32>(colors), &pixels, error)) {
        return VF_ERR_VALIDATION;
    }
    write_edit(out, *d, *part, model::image_voxels(part->volume, img, pixels, desc, mode));
    return VF_OK;
}

// `min`/`max`, `only` and `selection` of the colouring commands.
bool get_filter(Document& d, Part& part, yyjson_val* p, model::PaintFilter* f, std::string* error) {
    bool given = false, selection = false;
    if (!get_box(p, &f->box, error, false, &given) || !get_color(d, p, "only", &f->only, error, false) ||
        !params::get_bool(p, "selection", false, &selection, error))
        return false;
    const IBox bounds = part.volume.bounds();
    f->box = given ? f->box.intersect(bounds) : bounds;
    if (selection) {
        if (d.selection.count() == 0 || d.selection.part != part.id) {
            *error = std::format("nothing is selected in part '{}': use model.select first", part.name);
            return false;
        }
        f->mask = &d.selection.mask;
    }
    return true;
}

bool get_color_list(Document& d, yyjson_val* v, usize min, std::vector<u16>* out, std::string* error) {
    if (!v || !yyjson_is_arr(v) || yyjson_arr_size(v) < min || yyjson_arr_size(v) > 256) {
        *error = std::format("'colors' must be an array of {}..256 colours", min);
        return false;
    }
    usize idx = 0, max = 0;
    yyjson_val* it = nullptr;
    yyjson_arr_foreach(v, idx, max, it) {
        u16 c = 0;
        if (!color_from(d, it, "colors", &c, error))
            return false;
        if (c == 0) {
            *error = "colors: \"empty\" is not a colour here (erase with model.brush or model.fill_box)";
            return false;
        }
        out->push_back(c);
    }
    return true;
}

VfResult palette_full(std::string* error) {
    *error = std::format("the palette is full ({} entries)", model::kMaxPalette);
    return VF_ERR_VALIDATION;
}

VfResult model_gradient(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p,
                    {"model", "part", "colors", "steps", "shape", "axis", "from", "to", "dither", "seed",
                     "only", "selection", "min", "max"},
                    error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_edit_part(*d, p, error);
    if (!part)
        return VF_ERR_INVALID_ARG;
    model::GradientDesc desc;
    model::PaintFilter filter;
    std::vector<u16> stops;
    std::string_view shape = "linear";
    i32 axis = 1, steps = 0;
    bool has_from = false, has_to = false;
    if (!get_color_list(*d, params::get(p, "colors"), 2, &stops, error) ||
        !params::get_str(p, "shape", &shape, error, false) || !get_axis(p, "axis", 1, &axis, error) ||
        !get_i32(p, "steps", std::max<i32>(8, static_cast<i32>(stops.size())), static_cast<i32>(stops.size()),
                 256, &steps, error) ||
        !get_f32(p, "dither", 0.0f, 0.0f, 1.0f, &desc.dither, error) ||
        !params::get_u64(p, "seed", 0, 0, ~0ull >> 1, &desc.seed, error) ||
        !get_point(p, "from", &desc.from, &has_from, error) ||
        !get_point(p, "to", &desc.to, &has_to, error) || !get_filter(*d, *part, p, &filter, error))
        return VF_ERR_INVALID_ARG;
    if (shape != "linear" && shape != "radial") {
        *error = "'shape' must be \"linear\" or \"radial\"";
        return VF_ERR_INVALID_ARG;
    }
    desc.radial = shape == "radial";
    if (has_from != has_to) {
        *error = "'from' and 'to' go together";
        return VF_ERR_INVALID_ARG;
    }
    if (!has_from) { // across the coloured box: along the axis, or from its centre to a corner
        const IBox b = filter.mask ? filter.box.intersect(filter.mask->bounds()) : filter.box;
        const f32 lo[3] = {static_cast<f32>(b.min.x), static_cast<f32>(b.min.y), static_cast<f32>(b.min.z)};
        const f32 hi[3] = {static_cast<f32>(b.max.x), static_cast<f32>(b.max.y), static_cast<f32>(b.max.z)};
        const Point3 mid{(lo[0] + hi[0]) * 0.5f, (lo[1] + hi[1]) * 0.5f, (lo[2] + hi[2]) * 0.5f};
        if (desc.radial) {
            desc.from = mid;
            desc.to = {hi[0], hi[1], hi[2]};
        } else {
            f32 a[3] = {mid.x, mid.y, mid.z}, c[3] = {mid.x, mid.y, mid.z};
            a[axis] = lo[axis];
            c[axis] = hi[axis];
            desc.from = {a[0], a[1], a[2]};
            desc.to = {c[0], c[1], c[2]};
        }
    }
    if (!model::blend_colors(d->model, stops, static_cast<u32>(steps), &desc.table))
        return palette_full(error);
    write_edit(out, *d, *part, model::gradient(part->volume, desc, filter));
    return VF_OK;
}

VfResult model_color_noise(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p,
                    {"model", "part", "colors", "variation", "shades", "scale", "amount", "seed", "only",
                     "selection", "min", "max"},
                    error))
        return VF_ERR_INVALID_ARG;
    Document* d = get_doc(e, p, error);
    if (!d)
        return VF_ERR_NOT_FOUND;
    Part* part = get_edit_part(*d, p, error);
    if (!part)
        return VF_ERR_INVALID_ARG;
    model::ColorNoiseDesc desc;
    model::PaintFilter filter;
    f32 variation = 0;
    i32 shades = 5;
    if (!get_f32(p, "variation", 0.1f, 0.0f, 1.0f, &variation, error) ||
        !get_i32(p, "shades", 5, 2, 32, &shades, error) ||
        !get_i32(p, "scale", 1, 1, 256, &desc.scale, error) ||
        !get_f32(p, "amount", 1.0f, 0.0f, 1.0f, &desc.amount, error) ||
        !params::get_u64(p, "seed", 0, 0, ~0ull >> 1, &desc.seed, error) ||
        !get_filter(*d, *part, p, &filter, error))
        return VF_ERR_INVALID_ARG;
    desc.rows.resize(1);
    if (yyjson_val* list = params::get(p, "colors")) {
        if (params::get(p, "variation") || params::get(p, "shades")) {
            *error = "give either 'colors' or 'variation' and 'shades' (shades of the voxels' own colours)";
            return VF_ERR_INVALID_ARG;
        }
        if (!get_color_list(*d, list, 1, &desc.rows[0], error))
            return VF_ERR_INVALID_ARG;
    } else {
        std::vector<u8> used(d->model.palette.size());
        part->volume.visit_box(filter.box, [&](IVec3 q, u16 c) {
            if (c != 0 && (filter.only == 0 || c == filter.only) && (!filter.mask || filter.mask->get(q))) {
                used[c] = 1;
            }
        });
        desc.rows.resize(used.size());
        for (usize c = 1; c < used.size(); ++c) {
            if (used[c] && !model::color_shades(d->model, static_cast<u16>(c), variation,
                                                static_cast<u32>(shades), &desc.rows[c]))
                return palette_full(error);
        }
    }
    write_edit(out, *d, *part, model::color_noise(part->volume, desc, filter));
    return VF_OK;
}

} // namespace

#define VF_M_CURVE                                                                                           \
    "\"curve\":{\"type\":\"string\",\"enum\":[\"line\",\"smooth\"],\"default\":\"line\",\"description\":"    \
    "\"straight lines between the points or a smooth curve through them\"}"
#define VF_M_FILTER                                                                                          \
    VF_M_VEC3("min", "corner of the box to colour (default: the whole part)")                                \
    "," VF_M_VEC3("max", "opposite corner, inclusive") "," VF_M_COLOR(                                       \
        "only") ",\"selection\":{\"type\":\"boolean\",\"default\":false,\"description\":\"only selected "    \
                "voxels\"}"
#define VF_M_SEED "\"seed\":{\"type\":\"integer\",\"minimum\":0,\"default\":0}"

void register_generate_commands(VfEngine& e) {
    constexpr u32 kEdit = VF_CMD_FLAG_AI_EXPOSED;
    const NativeCommandDesc list[] = {
        {"model.sculpt", CmdKind::Command, kEdit,
         "Sculpts the surface with a soft brush along a stroke. draw: raise along the surface normal; clay: "
         "add a flat layer and fill dents; smooth: round off; flatten: level to the mean height; inflate: "
         "grow in all directions; grab: pull the voxels at the first point to the last one; pinch: draw "
         "towards the brush axis; crease: cut a sharp groove. Points are voxels of the surface.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT
         ",\"brush\":{\"type\":\"string\",\"enum\":[\"draw\",\"clay\",\"smooth\",\"flatten\",\"inflate\","
         "\"grab\",\"pinch\",\"crease\"],\"default\":\"draw\"}"
         ",\"points\":{\"type\":\"array\",\"minItems\":1,\"maxItems\":4096,\"items\":{\"type\":\"array\","
         "\"items\":{\"type\":\"integer\"},\"minItems\":3,\"maxItems\":3},\"description\":\"stroke points "
         "[x, y, z]; long gaps are filled with dabs every half radius\"}"
         ",\"radius\":{\"type\":\"number\",\"minimum\":1,\"maximum\":48,\"default\":6}"
         ",\"strength\":{\"type\":\"number\",\"minimum\":-8,\"maximum\":8,\"default\":1,\"description\":"
         "\"voxels per dab in the centre, negative reverses the brush; smooth: number of passes; grab: not "
         "used\"}"
         "," VF_M_COLOR("color") ",\"normal\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},"
                                 "\"minItems\":3,\"maxItems\":3,\"description\":\"direction of the brush "
                                 "(default: estimated from the surface under each dab)\"}"
                                 ",\"first_dab\":{\"type\":\"integer\",\"minimum\":0,\"default\":0,"
                                 "\"description\":\"number of the first dab when a stroke is sent in several "
                                 "commands: weak dabs then add up smoothly\"}"
                                 "},\"required\":[\"points\"],\"additionalProperties\":false}",
         recorded<model_sculpt>},
        {"model.lathe", CmdKind::Command, kEdit,
         "Body of revolution: turns a profile of [radius, height] points around an axis (vase, column, "
         "wheel). The profile is filled to the axis; with `closed` it is an outline of its own (ring, wall "
         "with a hole).",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT
         ",\"profile\":{\"type\":\"array\",\"minItems\":2,\"maxItems\":4096,\"items\":{\"type\":\"array\","
         "\"items\":{\"type\":\"number\"},\"minItems\":2,\"maxItems\":2},\"description\":\"[radius, height] "
         "in voxels; height 0 is the bottom face of the voxel `at`\"}"
         "," VF_M_VEC3("at", "voxel on the axis at height 0 (default [0, 0, 0])") "," VF_M_AXIS(
             "axis",
             "y") "," VF_M_CURVE ",\"closed\":{\"type\":\"boolean\",\"default\":false}"
                  ",\"even\":{\"type\":\"boolean\",\"default\":false,\"description\":\"axis at the low "
                  "corner of `at` "
                  "(even widths) instead of its centre (odd widths)\"}"
                  "," VF_M_COLOR("color") "," VF_M_MODE
                                          "},\"required\":[\"profile\"],\"additionalProperties\":false}",
         recorded<model_lathe>},
        {"model.tube", CmdKind::Command, kEdit,
         "A round tube through points: pipes, ropes, horns, branches. Each point may have its own radius.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT
         ",\"points\":{\"type\":\"array\",\"minItems\":2,\"maxItems\":4096,\"items\":{\"type\":\"array\","
         "\"items\":{\"type\":\"number\"},\"minItems\":3,\"maxItems\":4},\"description\":\"[x, y, z] or "
         "[x, y, z, radius]; whole numbers are voxel centres\"}"
         ",\"radius\":{\"type\":\"number\",\"minimum\":0,\"maximum\":256,\"default\":1,\"description\":"
         "\"of points without their own radius; 0: a thin line\"}"
         "," VF_M_CURVE ",\"closed\":{\"type\":\"boolean\",\"default\":false,\"description\":\"join the last "
         "point to the first\"}"
         "," VF_M_COLOR("color") "," VF_M_MODE "},\"required\":[\"points\"],\"additionalProperties\":false}",
         recorded<model_tube>},
        {"model.image", CmdKind::Command, kEdit,
         "Turns a PNG or JPEG into voxels. flat: a slab (pixel art, signs); height: columns as high as the "
         "pixel is bright; layers: the picture is a column of equal frames, top layer first. Transparent "
         "pixels are empty. An ascii_slice along `axis` shows the picture upright.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT
         ",\"path\":{\"type\":\"string\",\"description\":\".png or .jpg file\"}"
         ",\"as\":{\"type\":\"string\",\"enum\":[\"flat\",\"height\",\"layers\"],\"default\":\"flat\"}"
         "," VF_M_VEC3(
             "at",
             "min corner of the result (default [0, 0, 0])") ",\"axis\":{\"type\":\"string\",\"enum\":[\"x\","
                                                             "\"y\",\"z\"],\"description\":\"direction the "
                                                             "picture "
                                                             "faces (default: z for flat, y for height and "
                                                             "layers)\"}"
                                                             ",\"depth\":{\"type\":\"integer\",\"minimum\":1,"
                                                             "\"maximum\":1024,\"description\":\"flat: "
                                                             "thickness "
                                                             "(default 1); height: the highest column "
                                                             "(default 16)\"}"
                                                             ",\"layers\":{\"type\":\"integer\",\"minimum\":"
                                                             "1,\"maximum\":1024,\"default\":1}"
                                                             ",\"width\":{\"type\":\"integer\",\"minimum\":0,"
                                                             "\"maximum\":2048,\"default\":0,\"description\":"
                                                             "\"scale the picture to this width in voxels; "
                                                             "0: one pixel is one voxel\"}"
                                                             ",\"colors\":{\"type\":\"integer\",\"minimum\":"
                                                             "0,\"maximum\":1024,\"default\":32,"
                                                             "\"description\":"
                                                             "\"at most this many colours are kept; 0: only "
                                                             "colours already in the palette\"}"
                                                             "," VF_M_COLOR(
                                                                 "color") "," VF_M_MODE
                                                                          "},\"required\":[\"path\"],"
                                                                          "\"additionalProperties\":false}",
         recorded<model_image>},
        {"model.gradient", CmdKind::Command, kEdit,
         "Recolours voxels with a gradient through `colors`: along an axis, between two points or outwards "
         "from a centre. New in-between colours are added to the palette.",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT
         ",\"colors\":{\"type\":\"array\",\"minItems\":2,\"maxItems\":256,\"items\":{\"type\":[\"integer\","
         "\"string\"]},\"description\":\"from the start to the end\"}"
         ",\"steps\":{\"type\":\"integer\",\"minimum\":2,\"maximum\":256,\"default\":8,\"description\":"
         "\"different colours in the gradient, not fewer than `colors`\"}"
         ",\"shape\":{\"type\":\"string\",\"enum\":[\"linear\",\"radial\"],\"default\":\"linear\"}"
         "," VF_M_AXIS("axis",
                       "y") ",\"from\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},"
                            "\"minItems\":3,\"maxItems\":3,\"description\":\"start (radial: centre); "
                            "default: the ends of the coloured box\"}"
                            ",\"to\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},"
                            "\"minItems\":3,\"maxItems\":3}"
                            ",\"dither\":{\"type\":\"number\",\"minimum\":0,\"maximum\":1,\"default\":0,"
                            "\"description\":\"mixes neighbouring bands\"}"
                            "," VF_M_SEED "," VF_M_FILTER
                            "},\"required\":[\"colors\"],\"additionalProperties\":false}",
         recorded<model_gradient>},
        {"model.color_noise", CmdKind::Command, kEdit,
         "Breaks up flat colours: spots of the given `colors`, or without them shades of each voxel's own "
         "colour (natural stone, wood, grass).",
         "{\"type\":\"object\",\"properties\":{" VF_M_MODEL "," VF_M_PART_EDIT
         ",\"colors\":{\"type\":\"array\",\"minItems\":1,\"maxItems\":256,\"items\":{\"type\":[\"integer\","
         "\"string\"]}}"
         ",\"variation\":{\"type\":\"number\",\"minimum\":0,\"maximum\":1,\"default\":0.1,\"description\":"
         "\"how much darker and lighter the shades get\"}"
         ",\"shades\":{\"type\":\"integer\",\"minimum\":2,\"maximum\":32,\"default\":5}"
         ",\"scale\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":256,\"default\":1,\"description\":"
         "\"size "
         "of the spots in voxels; 1: every voxel by itself\"}"
         ",\"amount\":{\"type\":\"number\",\"minimum\":0,\"maximum\":1,\"default\":1,\"description\":\"share "
         "of voxels that change\"}"
         "," VF_M_SEED "," VF_M_FILTER "},\"additionalProperties\":false}",
         recorded<model_color_noise>},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
