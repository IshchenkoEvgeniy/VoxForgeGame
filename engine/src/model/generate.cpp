#include "model/generate.h"

#include "core/noise.h"

#include <algorithm>
#include <cmath>

namespace vf::model {
namespace {

i32& comp(IVec3& v, i32 axis) {
    return axis == 0 ? v.x : axis == 1 ? v.y : v.z;
}
i32 comp(const IVec3& v, i32 axis) {
    return axis == 0 ? v.x : axis == 1 ? v.y : v.z;
}

f32 catmull(f32 a, f32 b, f32 c, f32 d, f32 t) {
    return 0.5f *
           (2 * b + (c - a) * t + (2 * a - 5 * b + 4 * c - d) * t * t + (3 * b - a - 3 * c + d) * t * t * t);
}

// Even white noise in [0, 1).
f32 hash01(u64 seed, IVec3 p) {
    return static_cast<f32>(noise::hash3(seed, p.x, p.y, p.z) >> 40) / static_cast<f32>(1u << 24);
}

bool passes(const PaintFilter& f, IVec3 p, u16 old) {
    return old != 0 && (f.only == 0 || old == f.only) && (!f.mask || f.mask->get(p) != 0);
}

// Like Model::find_or_add_rgba, but the material belongs to the colour.
u32 find_or_add_entry(Model& m, PaletteEntry e) {
    e.name.clear();
    for (u32 i = 1; i < m.palette.size(); ++i) {
        const PaletteEntry& p = m.palette[i];
        if (p.r == e.r && p.g == e.g && p.b == e.b && p.a == e.a && p.material == e.material &&
            p.roughness == e.roughness && p.emission == e.emission) {
            return i;
        }
    }
    if (m.palette.size() >= kMaxPalette) {
        return 0;
    }
    m.palette.push_back(std::move(e));
    return static_cast<u32>(m.palette.size() - 1);
}

u8 to_u8(f32 v) {
    return static_cast<u8>(std::clamp(std::floor(v + 0.5f), 0.0f, 255.0f));
}

} // namespace

void sample_curve(const std::vector<CurvePoint>& points, bool smooth, bool closed, f32 step,
                  std::vector<CurvePoint>* out) {
    out->clear();
    const i32 n = static_cast<i32>(points.size());
    if (n == 0) {
        return;
    }
    out->push_back(points[0]);
    const i32 spans = closed && n > 2 ? n : n - 1;
    auto pt = [&](i32 i) -> const CurvePoint& {
        return points[static_cast<usize>(spans == n ? (i % n + n) % n : std::clamp(i, 0, n - 1))];
    };
    for (i32 s = 0; s < spans; ++s) {
        const CurvePoint &a = pt(s - 1), &b = pt(s), &c = pt(s + 1), &d = pt(s + 2);
        if (!smooth) {
            out->push_back(c);
            continue;
        }
        const f32 dx = c.p.x - b.p.x, dy = c.p.y - b.p.y, dz = c.p.z - b.p.z;
        const i32 k =
            std::clamp(static_cast<i32>(std::ceil(std::sqrt(dx * dx + dy * dy + dz * dz) / step)), 1, 256);
        for (i32 i = 1; i < k; ++i) {
            const f32 t = static_cast<f32>(i) / static_cast<f32>(k);
            out->push_back({{catmull(a.p.x, b.p.x, c.p.x, d.p.x, t), catmull(a.p.y, b.p.y, c.p.y, d.p.y, t),
                             catmull(a.p.z, b.p.z, c.p.z, d.p.z, t)},
                            std::max(0.0f, catmull(a.r, b.r, c.r, d.r, t))});
        }
        out->push_back(c);
    }
}

IBox lathe_box(const LatheDesc& d) {
    f32 r = 0, lo = 0, hi = 0;
    bool first = true;
    // A Catmull-Rom curve may leave the box of its points: measure the sampled curve.
    std::vector<CurvePoint> samples;
    sample_curve(d.profile, d.smooth, d.closed, 1.0f, &samples);
    for (const CurvePoint& p : samples) {
        r = std::max(r, p.p.x);
        lo = first ? p.p.y : std::min(lo, p.p.y);
        hi = first ? p.p.y : std::max(hi, p.p.y);
        first = false;
    }
    const i32 ri = static_cast<i32>(std::ceil(r)) + 1;
    IVec3 min = d.at - IVec3{ri, ri, ri}, max = d.at + IVec3{ri, ri, ri};
    comp(min, d.axis) = comp(d.at, d.axis) + static_cast<i32>(std::floor(lo));
    comp(max, d.axis) = comp(d.at, d.axis) + static_cast<i32>(std::ceil(hi)) - 1;
    return {min, max};
}

u64 lathe(voxel::Volume& v, const LatheDesc& d, EditMode mode, u16 color) {
    std::vector<CurvePoint> outline;
    sample_curve(d.profile, d.smooth, d.closed, 1.0f, &outline);
    if (outline.empty()) {
        return 0;
    }
    if (!d.closed) { // close through the axis
        CurvePoint top = outline.back(), bottom = outline.front();
        top.p.x = bottom.p.x = 0;
        outline.push_back(top);
        outline.push_back(bottom);
    }
    const IBox box = lathe_box(d);
    // Squared radii where the outline crosses the middle of each layer; inside between odd and even.
    const i32 layers = comp(box.max, d.axis) - comp(box.min, d.axis) + 1;
    std::vector<std::vector<f32>> crossings(static_cast<usize>(std::max(layers, 0)));
    for (i32 l = 0; l < layers; ++l) {
        const f32 h = static_cast<f32>(comp(box.min, d.axis) + l - comp(d.at, d.axis)) + 0.5f;
        std::vector<f32>& row = crossings[static_cast<usize>(l)];
        for (usize i = 0; i < outline.size(); ++i) {
            const Point3 a = outline[i].p, b = outline[(i + 1) % outline.size()].p;
            if ((a.y <= h) != (b.y <= h)) {
                const f32 r = std::max(0.0f, a.x + (b.x - a.x) * (h - a.y) / (b.y - a.y));
                row.push_back(r * r);
            }
        }
        std::sort(row.begin(), row.end());
    }
    const i32 u = d.axis == 0 ? 1 : 0, w = d.axis == 2 ? 1 : 2;
    const f32 half = d.even ? 0.5f : 0.0f;
    return v.apply_box(box, mode != EditMode::Add, [&](IVec3 p, u16 old) {
        const f32 du = static_cast<f32>(comp(p, u) - comp(d.at, u)) + half;
        const f32 dw = static_cast<f32>(comp(p, w) - comp(d.at, w)) + half;
        const f32 r2 = du * du + dw * dw;
        bool inside = false;
        for (const f32 c : crossings[static_cast<usize>(comp(p, d.axis) - comp(box.min, d.axis))]) {
            if (c > r2) {
                break;
            }
            inside = !inside;
        }
        // Closed through the axis: the first crossing is the axis itself (radius 0).
        return inside ? apply_mode(mode, old, color) : old;
    });
}

namespace {
// Half the diagonal of a voxel: thinner tubes would fall apart on diagonals.
constexpr f32 kMinTube = 0.87f;

IBox segment_box(const CurvePoint& a, const CurvePoint& b) {
    const f32 r = std::max({a.r, b.r, kMinTube});
    auto lo = [&](f32 x, f32 y) { return static_cast<i32>(std::ceil(std::min(x, y) - r)); };
    auto hi = [&](f32 x, f32 y) { return static_cast<i32>(std::floor(std::max(x, y) + r)); };
    return {{lo(a.p.x, b.p.x), lo(a.p.y, b.p.y), lo(a.p.z, b.p.z)},
            {hi(a.p.x, b.p.x), hi(a.p.y, b.p.y), hi(a.p.z, b.p.z)}};
}
} // namespace

u64 tube_work(const std::vector<CurvePoint>& samples) {
    u64 work = 0;
    for (usize i = 0; i < samples.size(); ++i) {
        work += static_cast<u64>(segment_box(samples[i == 0 ? 0 : i - 1], samples[i]).volume());
    }
    return work;
}

u64 tube(voxel::Volume& v, const std::vector<CurvePoint>& samples, EditMode mode, u16 color) {
    u64 changed = 0;
    for (usize i = samples.size() > 1 ? 1 : 0; i < samples.size(); ++i) {
        const CurvePoint &a = samples[i == 0 ? 0 : i - 1], &b = samples[i];
        const f32 dx = b.p.x - a.p.x, dy = b.p.y - a.p.y, dz = b.p.z - a.p.z;
        const f32 len2 = dx * dx + dy * dy + dz * dz;
        changed += v.apply_box(segment_box(a, b), mode != EditMode::Add, [&](IVec3 p, u16 old) {
            const f32 px = static_cast<f32>(p.x) - a.p.x, py = static_cast<f32>(p.y) - a.p.y,
                      pz = static_cast<f32>(p.z) - a.p.z;
            const f32 t = len2 > 0 ? std::clamp((px * dx + py * dy + pz * dz) / len2, 0.0f, 1.0f) : 0.0f;
            const f32 ox = px - dx * t, oy = py - dy * t, oz = pz - dz * t;
            const f32 r = std::max(a.r + (b.r - a.r) * t, kMinTube); // never thinner than a connected line
            return ox * ox + oy * oy + oz * oz <= r * r ? apply_mode(mode, old, color) : old;
        });
    }
    return changed;
}

IBox image_box(const Image& img, const ImageDesc& d) {
    const ViewAxes axes = slice_axes(d.axis);
    IVec3 size{1, 1, 1};
    comp(size, axes.col_axis) = img.width;
    comp(size, axes.row_axis) = d.as == ImageAs::Layers ? img.height / d.layers : img.height;
    comp(size, d.axis) = d.as == ImageAs::Layers ? d.layers : d.depth;
    return {d.at, d.at + size - IVec3{1, 1, 1}};
}

u64 image_voxels(voxel::Volume& v, const Image& img, const std::vector<u16>& colors, const ImageDesc& d,
                 EditMode mode) {
    const ViewAxes axes = slice_axes(d.axis);
    const IBox box = image_box(img, d);
    const IVec3 size = box.size();
    const i32 rows = comp(size, axes.row_axis);
    return v.apply_box(box, mode != EditMode::Add, [&](IVec3 p, u16 old) {
        const IVec3 q = p - box.min;
        i32 col = comp(q, axes.col_axis), row = comp(q, axes.row_axis);
        const i32 layer = comp(q, d.axis);
        col = axes.col_dir > 0 ? col : img.width - 1 - col;
        row = axes.row_dir > 0 ? row : rows - 1 - row;
        if (d.as == ImageAs::Layers) {
            row += (d.layers - 1 - layer) * rows;
        }
        const u16 c =
            colors[static_cast<usize>(row) * static_cast<usize>(img.width) + static_cast<usize>(col)];
        if (c == 0) {
            return old;
        }
        if (d.as == ImageAs::Height) {
            const u32 rgb = img.at(col, row);
            const u32 luma = ((rgb & 0xFF) * 54 + (rgb >> 8 & 0xFF) * 183 + (rgb >> 16 & 0xFF) * 19) >> 8;
            if (layer > static_cast<i32>((luma * static_cast<u32>(d.depth - 1) + 127) / 255)) {
                return old;
            }
        }
        return apply_mode(mode, old, c);
    });
}

u64 gradient(voxel::Volume& v, const GradientDesc& d, const PaintFilter& f) {
    const f32 dx = d.to.x - d.from.x, dy = d.to.y - d.from.y, dz = d.to.z - d.from.z;
    const f32 len2 = dx * dx + dy * dy + dz * dz;
    const i32 last = static_cast<i32>(d.table.size()) - 1;
    return v.apply_box(f.box, true, [&](IVec3 p, u16 old) {
        if (!passes(f, p, old)) {
            return old;
        }
        const f32 px = static_cast<f32>(p.x) - d.from.x, py = static_cast<f32>(p.y) - d.from.y,
                  pz = static_cast<f32>(p.z) - d.from.z;
        f32 t = 0;
        if (len2 > 0) {
            t = d.radial ? std::sqrt((px * px + py * py + pz * pz) / len2)
                         : (px * dx + py * dy + pz * dz) / len2;
        }
        const f32 pos = std::clamp(t, 0.0f, 1.0f) * static_cast<f32>(last);
        const f32 jitter = d.dither > 0 ? (hash01(d.seed, p) - 0.5f) * d.dither : 0.0f;
        const i32 i = static_cast<i32>(std::floor(pos + 0.5f + jitter));
        return d.table[static_cast<usize>(std::clamp(i, 0, last))];
    });
}

u64 color_noise(voxel::Volume& v, const ColorNoiseDesc& d, const PaintFilter& f) {
    return v.apply_box(f.box, true, [&](IVec3 p, u16 old) {
        if (!passes(f, p, old) || (d.amount < 1.0f && hash01(d.seed + 1, p) >= d.amount)) {
            return old;
        }
        const std::vector<u16>& row = old < d.rows.size() && !d.rows[old].empty() ? d.rows[old] : d.rows[0];
        if (row.empty()) {
            return old;
        }
        f32 u = 0;
        if (d.scale <= 1) {
            u = hash01(d.seed, p);
        } else { // gradient noise gathers around 0: stretch it so that the outer colours appear too
            const f32 n = static_cast<f32>(noise::noise3(d.seed, p.x, p.y, p.z, d.scale)) /
                          static_cast<f32>(noise::kOne);
            u = std::clamp(0.5f + n, 0.0f, 0.999999f);
        }
        const usize i = static_cast<usize>(u * static_cast<f32>(row.size()));
        return row[std::min(i, row.size() - 1)];
    });
}

bool blend_colors(Model& m, const std::vector<u16>& stops, u32 steps, std::vector<u16>* out) {
    out->clear();
    for (u32 i = 0; i < steps; ++i) {
        const f32 t = steps == 1 ? 0.0f
                                 : static_cast<f32>(i) * static_cast<f32>(stops.size() - 1) /
                                       static_cast<f32>(steps - 1);
        const usize k = std::min(static_cast<usize>(t), stops.size() - 1);
        const f32 s = t - static_cast<f32>(k);
        if (s < 1e-4f || k + 1 == stops.size()) {
            out->push_back(stops[k]);
            continue;
        }
        if (s > 1.0f - 1e-4f) {
            out->push_back(stops[k + 1]);
            continue;
        }
        const PaletteEntry a = m.palette[stops[k]], b = m.palette[stops[k + 1]];
        PaletteEntry e = s < 0.5f ? a : b;
        auto mix = [s](u8 x, u8 y) {
            return to_u8(static_cast<f32>(x) + (static_cast<f32>(y) - static_cast<f32>(x)) * s);
        };
        e.r = mix(a.r, b.r);
        e.g = mix(a.g, b.g);
        e.b = mix(a.b, b.b);
        e.a = mix(a.a, b.a);
        const u32 index = find_or_add_entry(m, std::move(e));
        if (index == 0) {
            return false;
        }
        out->push_back(static_cast<u16>(index));
    }
    return true;
}

bool color_shades(Model& m, u16 color, f32 variation, u32 count, std::vector<u16>* out) {
    out->clear();
    for (u32 i = 0; i < count; ++i) {
        const f32 k =
            count == 1 ? 0.0f : (2.0f * static_cast<f32>(i) / static_cast<f32>(count - 1) - 1.0f) * variation;
        if (std::abs(k) < 1e-4f) {
            out->push_back(color);
            continue;
        }
        PaletteEntry e = m.palette[color];
        auto shade = [k](u8 x) { // darker: towards black, lighter: towards white
            const f32 v = static_cast<f32>(x);
            return to_u8(k < 0 ? v * (1.0f + k) : v + (255.0f - v) * k);
        };
        e.r = shade(e.r);
        e.g = shade(e.g);
        e.b = shade(e.b);
        const u32 index = find_or_add_entry(m, std::move(e));
        if (index == 0) {
            return false;
        }
        out->push_back(static_cast<u16>(index));
    }
    return true;
}

} // namespace vf::model
