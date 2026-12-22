#include "model/ops.h"

#include <algorithm>
#include <cmath>
#include <format>

namespace vf::model {
namespace {

i32 axis_of(IVec3 p, i32 axis) {
    return axis == 0 ? p.x : axis == 1 ? p.y : p.z;
}
void set_axis(IVec3* p, i32 axis, i32 v) {
    (axis == 0 ? p->x : axis == 1 ? p->y : p->z) = v;
}
const char* axis_letter(i32 axis) {
    return axis == 0 ? "x" : axis == 1 ? "y" : "z";
}

// Inside test of a primitive at voxel `p` (voxel centres, normalized to the box).
struct ShapeTest {
    PrimitiveDesc d;
    f64 c[3], h[3];
    f64 torus_ring = 0, torus_tube = 0;

    explicit ShapeTest(const PrimitiveDesc& desc) : d(desc) {
        const IVec3 s = d.box.size();
        const i32 mins[3] = {d.box.min.x, d.box.min.y, d.box.min.z};
        const i32 sizes[3] = {s.x, s.y, s.z};
        for (i32 i = 0; i < 3; ++i) {
            h[i] = sizes[i] * 0.5;
            c[i] = mins[i] + h[i];
        }
        const i32 u = (d.axis + 1) % 3, v = (d.axis + 2) % 3;
        torus_tube = h[d.axis];
        torus_ring = std::min(h[u], h[v]) - torus_tube;
    }

    bool inside(IVec3 p) const {
        if (!d.box.contains(p)) {
            return false;
        }
        const f64 pc[3] = {p.x + 0.5, p.y + 0.5, p.z + 0.5};
        f64 q[3];
        for (i32 i = 0; i < 3; ++i) {
            q[i] = (pc[i] - c[i]) / h[i];
        }
        const i32 a = d.axis, u = (a + 1) % 3, v = (a + 2) % 3;
        switch (d.shape) {
        case Shape::Box:
            return true;
        case Shape::Ellipsoid:
            return q[0] * q[0] + q[1] * q[1] + q[2] * q[2] <= 1.0;
        case Shape::Cylinder:
            return q[u] * q[u] + q[v] * q[v] <= 1.0;
        case Shape::Cone:
        case Shape::Pyramid: {
            f64 t = (q[a] + 1.0) * 0.5; // 0 at the low end of the axis, 1 at the high end
            if (d.flip) {
                t = 1.0 - t;
            }
            const f64 r = 1.0 - t;
            if (d.shape == Shape::Cone) {
                return q[u] * q[u] + q[v] * q[v] <= r * r;
            }
            return std::max(std::abs(q[u]), std::abs(q[v])) <= r;
        }
        case Shape::Torus: {
            const f64 du = pc[u] - c[u], dv = pc[v] - c[v], da = pc[a] - c[a];
            const f64 ring = std::sqrt(du * du + dv * dv) - torus_ring;
            return ring * ring + da * da <= torus_tube * torus_tube;
        }
        }
        return false;
    }

    bool shell(IVec3 p) const {
        if (!inside(p)) {
            return false;
        }
        if (d.hollow <= 0) {
            return true;
        }
        constexpr IVec3 kDirs[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        for (const IVec3 dir : kDirs) {
            for (i32 t = 1; t <= d.hollow; ++t) {
                if (!inside(IVec3{p.x + dir.x * t, p.y + dir.y * t, p.z + dir.z * t})) {
                    return true;
                }
            }
        }
        return false;
    }
};

} // namespace

bool parse_edit_mode(std::string_view s, EditMode* out) {
    if (s == "add") {
        *out = EditMode::Add;
    } else if (s == "remove") {
        *out = EditMode::Remove;
    } else if (s == "paint") {
        *out = EditMode::Paint;
    } else {
        return false;
    }
    return true;
}

bool parse_shape(std::string_view s, Shape* out) {
    constexpr std::pair<const char*, Shape> kShapes[] = {
        {"box", Shape::Box},   {"ellipsoid", Shape::Ellipsoid}, {"cylinder", Shape::Cylinder},
        {"cone", Shape::Cone}, {"pyramid", Shape::Pyramid},     {"torus", Shape::Torus},
    };
    for (const auto& [name, shape] : kShapes) {
        if (s == name) {
            *out = shape;
            return true;
        }
    }
    return false;
}

u64 fill_box(voxel::Volume& v, const IBox& box, EditMode mode, u16 color) {
    if (mode == EditMode::Paint) {
        return v.apply_box(box, true, [&](IVec3, u16 old) { return apply_mode(mode, old, color); });
    }
    const u16 value = mode == EditMode::Add ? color : u16{0};
    const u64 before = v.count();
    // Count changes exactly for the result: voxels that differ from `value` before the fill.
    u64 changed = 0;
    if (value == 0) {
        changed = before;
        v.fill_box(box, 0);
        return changed - v.count();
    }
    changed = static_cast<u64>(box.volume());
    v.apply_box(box, true, [&](IVec3, u16 old) {
        changed -= old == value;
        return old;
    });
    v.fill_box(box, value);
    return changed;
}

bool draw_primitive(voxel::Volume& v, const PrimitiveDesc& d, EditMode mode, u16 color, u64* changed,
                    std::string* error) {
    const ShapeTest test(d);
    if (d.shape == Shape::Torus && test.torus_ring < 0.0) {
        *error =
            std::format("torus: the box is too thin for the ring: along {} it is {} voxels, so the box must "
                        "be at least {} voxels wide on the other two axes",
                        axis_letter(d.axis), test.torus_tube * 2, test.torus_tube * 4);
        return false;
    }
    if (d.shape == Shape::Box && d.hollow <= 0) {
        *changed = fill_box(v, d.box, mode, color);
        return true;
    }
    *changed = v.apply_box(d.box, mode == EditMode::Paint || mode == EditMode::Remove, [&](IVec3 p, u16 old) {
        return test.shell(p) ? apply_mode(mode, old, color) : old;
    });
    return true;
}

u64 draw_line(voxel::Volume& v, IVec3 a, IVec3 b, f32 radius, EditMode mode, u16 color) {
    u64 changed = 0;
    if (radius <= 0.0f) {
        // 3D Bresenham: the dominant axis steps every voxel.
        const i32 d[3] = {std::abs(b.x - a.x), std::abs(b.y - a.y), std::abs(b.z - a.z)};
        const i32 s[3] = {b.x > a.x ? 1 : -1, b.y > a.y ? 1 : -1, b.z > a.z ? 1 : -1};
        const i32 m = d[0] >= d[1] && d[0] >= d[2] ? 0 : d[1] >= d[2] ? 1 : 2;
        const i32 o1 = (m + 1) % 3, o2 = (m + 2) % 3;
        i32 e1 = 2 * d[o1] - d[m], e2 = 2 * d[o2] - d[m];
        IVec3 p = a;
        for (i32 i = 0; i <= d[m]; ++i) {
            const u16 old = v.get(p);
            const u16 nv = apply_mode(mode, old, color);
            if (nv != old) {
                v.set(p, nv);
                ++changed;
            }
            if (e1 > 0) {
                set_axis(&p, o1, axis_of(p, o1) + s[o1]);
                e1 -= 2 * d[m];
            }
            if (e2 > 0) {
                set_axis(&p, o2, axis_of(p, o2) + s[o2]);
                e2 -= 2 * d[m];
            }
            e1 += 2 * d[o1];
            e2 += 2 * d[o2];
            set_axis(&p, m, axis_of(p, m) + s[m]);
        }
        return changed;
    }
    const i32 r = static_cast<i32>(std::ceil(radius));
    const IBox box{min3(a, b) - IVec3{r, r, r}, max3(a, b) + IVec3{r, r, r}};
    const f64 ab[3] = {static_cast<f64>(b.x - a.x), static_cast<f64>(b.y - a.y), static_cast<f64>(b.z - a.z)};
    const f64 len2 = ab[0] * ab[0] + ab[1] * ab[1] + ab[2] * ab[2];
    const f64 r2 = static_cast<f64>(radius) * radius;
    return v.apply_box(box, mode != EditMode::Add, [&](IVec3 p, u16 old) {
        const f64 ap[3] = {static_cast<f64>(p.x - a.x), static_cast<f64>(p.y - a.y),
                           static_cast<f64>(p.z - a.z)};
        f64 t = len2 > 0 ? (ap[0] * ab[0] + ap[1] * ab[1] + ap[2] * ab[2]) / len2 : 0.0;
        t = std::clamp(t, 0.0, 1.0);
        f64 dist2 = 0;
        for (i32 i = 0; i < 3; ++i) {
            const f64 dd = ap[i] - t * ab[i];
            dist2 += dd * dd;
        }
        return dist2 <= r2 ? apply_mode(mode, old, color) : old;
    });
}

u64 brush_stroke(voxel::Volume& v, const IVec3* points, usize count, f32 radius, BrushShape shape,
                 EditMode mode, u16 color) {
    u64 changed = 0;
    if (shape == BrushShape::Sphere) {
        if (count == 1) {
            return draw_line(v, points[0], points[0], std::max(radius, 0.5f), mode, color);
        }
        for (usize i = 1; i < count; ++i) {
            changed += draw_line(v, points[i - 1], points[i], std::max(radius, 0.5f), mode, color);
        }
        return changed;
    }
    const i32 h = std::max(0, static_cast<i32>(std::floor(radius)));
    auto stamp = [&](IVec3 p) {
        changed += fill_box(v, {p - IVec3{h, h, h}, p + IVec3{h, h, h}}, mode, color);
    };
    // Integer floor((a * (steps - k) + b * k) / steps + 1/2): identical on every machine and
    // symmetric, so a stroke drawn backwards covers the same voxels.
    auto lerp = [](i32 a, i32 b, i32 k, i32 steps) {
        const i64 num = 2 * (static_cast<i64>(a) * (steps - k) + static_cast<i64>(b) * k) + steps;
        const i64 den = 2 * static_cast<i64>(steps);
        return static_cast<i32>(num >= 0 ? num / den : -((-num + den - 1) / den));
    };
    stamp(points[0]);
    for (usize i = 1; i < count; ++i) {
        const IVec3 a = points[i - 1], b = points[i];
        const i32 steps = std::max({std::abs(b.x - a.x), std::abs(b.y - a.y), std::abs(b.z - a.z)});
        for (i32 k = 1; k <= steps; ++k) {
            stamp({lerp(a.x, b.x, k, steps), lerp(a.y, b.y, k, steps), lerp(a.z, b.z, k, steps)});
        }
    }
    return changed;
}

u64 flood_fill(voxel::Volume& v, IVec3 start, u16 color, const IBox& limit, i32 plane_axis) {
    if (!limit.contains(start)) {
        return 0;
    }
    const u16 target = v.get(start);
    if (target == color) {
        return 0;
    }
    // A written voxel no longer equals `target`, so the volume itself marks visited voxels.
    std::vector<IVec3> stack{start};
    v.set(start, color);
    u64 changed = 1;
    constexpr IVec3 kDirs[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    while (!stack.empty()) {
        const IVec3 p = stack.back();
        stack.pop_back();
        for (i32 i = 0; i < 6; ++i) {
            if (plane_axis >= 0 && i / 2 == plane_axis) {
                continue;
            }
            const IVec3 n = p + kDirs[i];
            if (limit.contains(n) && v.get(n) == target) {
                v.set(n, color);
                ++changed;
                stack.push_back(n);
            }
        }
    }
    return changed;
}

u64 replace_color(voxel::Volume& v, const IBox& box, u16 from, u16 to) {
    return v.apply_box(box, true,
                       [&](IVec3, u16 old) { return old != 0 && (from == 0 || old == from) ? to : old; });
}

usize region_index(const IBox& box, IVec3 p) {
    const IVec3 s = box.size();
    return static_cast<usize>(p.x - box.min.x) +
           static_cast<usize>(p.z - box.min.z) * static_cast<usize>(s.x) +
           static_cast<usize>(p.y - box.min.y) * static_cast<usize>(s.x) * static_cast<usize>(s.z);
}

void read_region(const Model& m, const Part* only, const IBox& box, std::vector<u16>* out) {
    out->assign(static_cast<usize>(box.volume()), 0);
    if (box.empty()) {
        return;
    }
    std::vector<u16> tmp;
    for (const Part& p : m.parts) {
        if (only ? &p != only : !p.visible) {
            continue;
        }
        const IBox local{box.min - p.offset, box.max - p.offset};
        const IBox used = local.intersect(p.shown().bounds());
        if (used.empty()) {
            continue;
        }
        tmp.assign(static_cast<usize>(used.volume()), 0);
        p.shown().read_box(used, tmp.data());
        const IVec3 s = used.size();
        usize i = 0;
        for (i32 y = 0; y < s.y; ++y) {
            for (i32 z = 0; z < s.z; ++z) {
                for (i32 x = 0; x < s.x; ++x, ++i) {
                    if (tmp[i] != 0) {
                        (*out)[region_index(box, used.min + IVec3{x, y, z} + p.offset)] = tmp[i];
                    }
                }
            }
        }
    }
}

bool parse_view(std::string_view s, ViewAxes* out) {
    if (s == "front") {
        *out = {0, 1, 1, -1, 2, -1};
    } else if (s == "back") {
        *out = {0, -1, 1, -1, 2, 1};
    } else if (s == "right") {
        *out = {2, -1, 1, -1, 0, -1};
    } else if (s == "left") {
        *out = {2, 1, 1, -1, 0, 1};
    } else if (s == "top") {
        *out = {0, 1, 2, 1, 1, -1};
    } else if (s == "bottom") {
        *out = {0, 1, 2, -1, 1, 1};
    } else {
        return false;
    }
    return true;
}

ViewAxes slice_axes(i32 axis) {
    ViewAxes a{};
    (void)parse_view(axis == 0 ? "right" : axis == 1 ? "top" : "front", &a);
    return a;
}

std::string describe_axes(const ViewAxes& a) {
    return std::format("cols {}{}, rows {}{}, depth {}{}", axis_letter(a.col_axis), a.col_dir > 0 ? "+" : "-",
                       axis_letter(a.row_axis), a.row_dir > 0 ? "+" : "-", axis_letter(a.depth_axis),
                       a.depth_dir > 0 ? "+" : "-");
}

namespace {

// Model coordinate of picture pixel (col, row) at depth coordinate `d`.
IVec3 pixel_point(const ViewAxes& a, const IBox& box, i32 col, i32 row, i32 d) {
    IVec3 p{};
    const i32 c0 = a.col_dir > 0 ? axis_of(box.min, a.col_axis) : axis_of(box.max, a.col_axis);
    const i32 r0 = a.row_dir > 0 ? axis_of(box.min, a.row_axis) : axis_of(box.max, a.row_axis);
    set_axis(&p, a.col_axis, c0 + col * a.col_dir);
    set_axis(&p, a.row_axis, r0 + row * a.row_dir);
    set_axis(&p, a.depth_axis, d);
    return p;
}

void init_picture(const ViewAxes& a, const IBox& box, Picture* out) {
    const IVec3 s = box.size();
    out->box = box;
    out->width = axis_of(s, a.col_axis);
    out->height = axis_of(s, a.row_axis);
    out->color.assign(static_cast<usize>(out->width) * static_cast<usize>(out->height), 0);
    out->depth.clear();
}

} // namespace

void slice_picture(const Model& m, const Part* only, i32 axis, i32 layer, const IBox& box, Picture* out) {
    const ViewAxes a = slice_axes(axis);
    IBox b = box;
    set_axis(&b.min, axis, layer);
    set_axis(&b.max, axis, layer);
    init_picture(a, b, out);
    std::vector<u16> data;
    read_region(m, only, b, &data);
    for (i32 r = 0; r < out->height; ++r) {
        for (i32 c = 0; c < out->width; ++c) {
            out->color[static_cast<usize>(r) * out->width + c] =
                data[region_index(b, pixel_point(a, b, c, r, layer))];
        }
    }
}

void projection_picture(const Model& m, const Part* only, const ViewAxes& a, const IBox& box, Picture* out) {
    init_picture(a, box, out);
    out->depth.assign(out->color.size(), -1);
    const i32 depth_size = axis_of(box.size(), a.depth_axis);
    const i32 d0 = a.depth_dir > 0 ? axis_of(box.min, a.depth_axis) : axis_of(box.max, a.depth_axis);
    usize remaining = out->color.size();
    std::vector<u16> data;
    for (i32 k = 0; k < depth_size && remaining > 0; ++k) {
        const i32 d = d0 + k * a.depth_dir;
        IBox slab = box;
        set_axis(&slab.min, a.depth_axis, d);
        set_axis(&slab.max, a.depth_axis, d);
        read_region(m, only, slab, &data);
        for (i32 r = 0; r < out->height; ++r) {
            for (i32 c = 0; c < out->width; ++c) {
                const usize i = static_cast<usize>(r) * out->width + c;
                if (out->depth[i] >= 0) {
                    continue;
                }
                const u16 v = data[region_index(slab, pixel_point(a, slab, c, r, d))];
                if (v != 0) {
                    out->color[i] = v;
                    out->depth[i] = k;
                    --remaining;
                }
            }
        }
    }
}

void color_counts(const voxel::Volume& v, std::vector<u64>* counts) {
    counts->assign(65536, 0);
    std::vector<u16> values(voxel::kBrickVolume);
    for (const IVec3 bc : v.sorted_bricks()) {
        const voxel::Brick* b = v.find_brick(bc);
        u16 u = 0;
        if (b->uniform_value(&u)) {
            (*counts)[u] += voxel::kBrickVolume;
            continue;
        }
        b->decode(values.data());
        for (const u16 x : values) {
            ++(*counts)[x];
        }
    }
    (*counts)[0] = 0;
}

i64 count_components(const Model& m, const Part* only, const IBox& box, u64 max_voxels, u64* largest) {
    *largest = 0;
    if (box.empty()) {
        return 0;
    }
    if (static_cast<u64>(box.volume()) > max_voxels) {
        return -1;
    }
    std::vector<u16> data;
    read_region(m, only, box, &data);
    const IVec3 s = box.size();
    const i64 sx = s.x, sxz = static_cast<i64>(s.x) * s.z;
    i64 components = 0;
    std::vector<u32> stack;
    for (usize i = 0; i < data.size(); ++i) {
        if (data[i] == 0) {
            continue;
        }
        ++components;
        u64 size = 0;
        data[i] = 0; // visited voxels are cleared in the local copy
        stack.push_back(static_cast<u32>(i));
        while (!stack.empty()) {
            const i64 j = stack.back();
            stack.pop_back();
            ++size;
            const i64 x = j % sx, z = (j / sx) % s.z, y = j / sxz;
            const i64 nbr[6] = {x > 0 ? j - 1 : -1,   x + 1 < s.x ? j + 1 : -1,
                                z > 0 ? j - sx : -1,  z + 1 < s.z ? j + sx : -1,
                                y > 0 ? j - sxz : -1, y + 1 < s.y ? j + sxz : -1};
            for (const i64 n : nbr) {
                if (n >= 0 && data[static_cast<usize>(n)] != 0) {
                    data[static_cast<usize>(n)] = 0;
                    stack.push_back(static_cast<u32>(n));
                }
            }
        }
        *largest = std::max(*largest, size);
    }
    return components;
}

// ---- volume transform (Object mode R / S) ----

namespace {

struct Vec3f {
    f32 x, y, z;
};

// Quarter turns of `degrees` if it is a multiple of 90 (else -1).
i32 quarter_turns(f32 degrees) {
    const f32 q = std::round(degrees / 90.0f);
    if (std::abs(degrees - q * 90.0f) > 1e-4f) {
        return -1;
    }
    return ((static_cast<i32>(q) % 4) + 4) % 4;
}

// One quarter turn around `axis`, right-hand rule.
IVec3 turn(IVec3 p, i32 axis) {
    switch (axis) {
    case 0:
        return {p.x, -p.z, p.y};
    case 1:
        return {p.z, p.y, -p.x};
    default:
        return {-p.y, p.x, p.z};
    }
}

IVec3 exact_map(IVec3 p, const VolumeTransform& t, i32 turns) {
    if (t.mirror_axis == 0) {
        p.x = -1 - p.x;
    } else if (t.mirror_axis == 1) {
        p.y = -1 - p.y;
    } else if (t.mirror_axis == 2) {
        p.z = -1 - p.z;
    }
    for (i32 i = 0; i < turns; ++i) {
        p = turn(p, t.axis);
    }
    return p;
}

bool in_coord_range(const IBox& b) {
    const i32 lo = -kModelCoordLimit, hi = kModelCoordLimit - 1;
    return b.min.x >= lo && b.min.y >= lo && b.min.z >= lo && b.max.x <= hi && b.max.y <= hi && b.max.z <= hi;
}

u64 bricks_of(const IBox& b) {
    auto n = [](i32 lo, i32 hi) { return static_cast<u64>((hi >> 5) - (lo >> 5) + 1); };
    return n(b.min.x, b.max.x) * n(b.min.y, b.max.y) * n(b.min.z, b.max.z);
}

struct Mat3 {
    f32 m[3][3];
    Vec3f operator*(Vec3f v) const {
        return {m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z, m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z,
                m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z};
    }
};

} // namespace

bool is_exact(const VolumeTransform& t) {
    return t.scale[0] == 1 && t.scale[1] == 1 && t.scale[2] == 1 && quarter_turns(t.degrees) >= 0;
}

bool transform_volume(const voxel::Volume& src, const VolumeTransform& t, u64 max_bricks, voxel::Volume* out,
                      std::string* error) {
    out->clear();
    const IBox sb = src.bounds();
    if (sb.empty()) {
        return true;
    }
    for (const f32 s : t.scale) {
        if (!(std::abs(s) >= 1.0f / 64.0f && std::abs(s) <= 64.0f)) {
            *error = "scale must be within 1/64..64 on every axis (negative values mirror)";
            return false;
        }
    }
    std::vector<u16> values(voxel::kBrickVolume);
    if (is_exact(t)) {
        const i32 turns = quarter_turns(t.degrees);
        // Map the corners, then shift so the bounds stay centred (rounded toward zero, as in
        // transform_selected: a turn and its inverse shift by opposite amounts).
        const IVec3 a = exact_map(sb.min, t, turns), b = exact_map(sb.max, t, turns);
        IBox nb{{std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)},
                {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)}};
        IVec3 shift{((sb.min.x + sb.max.x) - (nb.min.x + nb.max.x)) / 2,
                    ((sb.min.y + sb.max.y) - (nb.min.y + nb.max.y)) / 2,
                    ((sb.min.z + sb.max.z) - (nb.min.z + nb.max.z)) / 2};
        if (t.has_center) {
            // exact_map is q = A p + o on voxel indices; the centre of voxel p is p + 0.5, and the
            // wanted turn is q + 0.5 = A (p + 0.5 - c) + c.
            const IVec3 o = exact_map({0, 0, 0}, t, turns);
            const IVec3 ax = exact_map({1, 0, 0}, t, turns) - o, ay = exact_map({0, 1, 0}, t, turns) - o,
                        az = exact_map({0, 0, 1}, t, turns) - o;
            const f32 h[3] = {t.center[0] - 0.5f, t.center[1] - 0.5f, t.center[2] - 0.5f};
            auto go = [&](f32 to, i32 from, i32 x, i32 y, i32 z) {
                return static_cast<i32>(std::floor(to - static_cast<f32>(x) * h[0] -
                                                   static_cast<f32>(y) * h[1] - static_cast<f32>(z) * h[2] +
                                                   0.5f)) -
                       from;
            };
            shift = {go(h[0], o.x, ax.x, ay.x, az.x), go(h[1], o.y, ax.y, ay.y, az.y),
                     go(h[2], o.z, ax.z, ay.z, az.z)};
        }
        nb = {nb.min + shift, nb.max + shift};
        if (!in_coord_range(nb)) {
            *error = "the transformed part would leave the model coordinate range";
            return false;
        }
        for (const IVec3 bc : src.sorted_bricks()) {
            src.find_brick(bc)->decode(values.data());
            const IVec3 base{bc.x * voxel::kBrickSize, bc.y * voxel::kBrickSize, bc.z * voxel::kBrickSize};
            for (u32 i = 0; i < voxel::kBrickVolume; ++i) {
                if (values[i] != 0) {
                    const IVec3 p = base + IVec3{static_cast<i32>(i & 31), static_cast<i32>(i >> 10),
                                                 static_cast<i32>((i >> 5) & 31)};
                    out->set(exact_map(p, t, turns) + shift, values[i]);
                }
            }
        }
        return true;
    }

    // Resampling: forward A = R * S * M around the centre c; each output voxel centre is mapped
    // back with the inverse and takes the source voxel it lands in.
    const f32 rad = t.degrees * 3.14159265358979f / 180.0f;
    const f32 cs = std::cos(rad), sn = std::sin(rad);
    Mat3 r{};
    const i32 u = (t.axis + 1) % 3, v = (t.axis + 2) % 3; // (u, v) rotates u towards v
    r.m[t.axis][t.axis] = 1;
    r.m[u][u] = cs;
    r.m[u][v] = -sn;
    r.m[v][u] = sn;
    r.m[v][v] = cs;
    f32 s[3] = {t.scale[0], t.scale[1], t.scale[2]};
    if (t.mirror_axis >= 0) {
        s[t.mirror_axis] = -s[t.mirror_axis];
    }
    Mat3 fwd{}, inv{};
    for (i32 i = 0; i < 3; ++i) {
        for (i32 j = 0; j < 3; ++j) {
            fwd.m[i][j] = r.m[i][j] * s[j];
            inv.m[i][j] = r.m[j][i] / s[i]; // (R S)^-1 = S^-1 R^T
        }
    }
    Vec3f c{(static_cast<f32>(sb.min.x) + static_cast<f32>(sb.max.x) + 1) * 0.5f,
            (static_cast<f32>(sb.min.y) + static_cast<f32>(sb.max.y) + 1) * 0.5f,
            (static_cast<f32>(sb.min.z) + static_cast<f32>(sb.max.z) + 1) * 0.5f};
    if (t.has_center) {
        c = {t.center[0], t.center[1], t.center[2]};
    }
    Vec3f lo{1e30f, 1e30f, 1e30f}, hi{-1e30f, -1e30f, -1e30f};
    for (u32 k = 0; k < 8; ++k) {
        const Vec3f corner{static_cast<f32>((k & 1) ? sb.max.x + 1 : sb.min.x),
                           static_cast<f32>((k & 2) ? sb.max.y + 1 : sb.min.y),
                           static_cast<f32>((k & 4) ? sb.max.z + 1 : sb.min.z)};
        const Vec3f y = fwd * Vec3f{corner.x - c.x, corner.y - c.y, corner.z - c.z};
        lo = {std::min(lo.x, y.x + c.x), std::min(lo.y, y.y + c.y), std::min(lo.z, y.z + c.z)};
        hi = {std::max(hi.x, y.x + c.x), std::max(hi.y, y.y + c.y), std::max(hi.z, y.z + c.z)};
    }
    auto flo = [](f32 x) { return static_cast<i32>(std::floor(x + 1e-4f)); };
    auto cei = [](f32 x) { return static_cast<i32>(std::ceil(x - 1e-4f)) - 1; };
    const IBox nb{{flo(lo.x), flo(lo.y), flo(lo.z)}, {cei(hi.x), cei(hi.y), cei(hi.z)}};
    if (std::abs(lo.x) > 1e7f || std::abs(hi.x) > 1e7f || std::abs(lo.y) > 1e7f || std::abs(hi.y) > 1e7f ||
        std::abs(lo.z) > 1e7f || std::abs(hi.z) > 1e7f || !in_coord_range(nb)) {
        *error = "the transformed part would leave the model coordinate range";
        return false;
    }
    if (bricks_of(nb) > max_bricks) {
        *error =
            std::format("the transformed part would span {} bricks (limit {}): scale it in smaller steps",
                        bricks_of(nb), max_bricks);
        return false;
    }
    for (i32 by = nb.min.y >> 5; by <= nb.max.y >> 5; ++by) {
        for (i32 bz = nb.min.z >> 5; bz <= nb.max.z >> 5; ++bz) {
            for (i32 bx = nb.min.x >> 5; bx <= nb.max.x >> 5; ++bx) {
                const IVec3 base{bx * 32, by * 32, bz * 32};
                // Skip output bricks whose preimage misses the source bounds.
                Vec3f plo{1e30f, 1e30f, 1e30f}, phi{-1e30f, -1e30f, -1e30f};
                for (u32 k = 0; k < 8; ++k) {
                    const Vec3f corner{static_cast<f32>(base.x + ((k & 1) ? 32 : 0)) - c.x,
                                       static_cast<f32>(base.y + ((k & 2) ? 32 : 0)) - c.y,
                                       static_cast<f32>(base.z + ((k & 4) ? 32 : 0)) - c.z};
                    const Vec3f x = inv * corner;
                    plo = {std::min(plo.x, x.x + c.x), std::min(plo.y, x.y + c.y),
                           std::min(plo.z, x.z + c.z)};
                    phi = {std::max(phi.x, x.x + c.x), std::max(phi.y, x.y + c.y),
                           std::max(phi.z, x.z + c.z)};
                }
                if (phi.x < static_cast<f32>(sb.min.x) || plo.x > static_cast<f32>(sb.max.x + 1) ||
                    phi.y < static_cast<f32>(sb.min.y) || plo.y > static_cast<f32>(sb.max.y + 1) ||
                    phi.z < static_cast<f32>(sb.min.z) || plo.z > static_cast<f32>(sb.max.z + 1)) {
                    continue;
                }
                for (i32 y = 0; y < 32; ++y) {
                    for (i32 z = 0; z < 32; ++z) {
                        for (i32 x = 0; x < 32; ++x) {
                            const IVec3 q = base + IVec3{x, y, z};
                            const Vec3f d{static_cast<f32>(q.x) + 0.5f - c.x,
                                          static_cast<f32>(q.y) + 0.5f - c.y,
                                          static_cast<f32>(q.z) + 0.5f - c.z};
                            const Vec3f pf = inv * d;
                            const IVec3 p{static_cast<i32>(std::floor(pf.x + c.x)),
                                          static_cast<i32>(std::floor(pf.y + c.y)),
                                          static_cast<i32>(std::floor(pf.z + c.z))};
                            if (p.x < sb.min.x || p.y < sb.min.y || p.z < sb.min.z || p.x > sb.max.x ||
                                p.y > sb.max.y || p.z > sb.max.z) {
                                continue;
                            }
                            if (const u16 val = src.get(p); val != 0) {
                                out->set(q, val);
                            }
                        }
                    }
                }
            }
        }
    }
    return true;
}
} // namespace vf::model
