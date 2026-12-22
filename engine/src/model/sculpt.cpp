#include "model/sculpt.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace vf::model {
namespace {

constexpr const char* kNames[] = {"draw", "clay", "smooth", "flatten", "inflate", "grab", "pinch", "crease"};
static_assert(std::size(kNames) == static_cast<usize>(SculptBrush::Count));

struct V3 {
    f32 x = 0, y = 0, z = 0;
    friend V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
    friend V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
    friend V3 operator*(V3 a, f32 s) { return {a.x * s, a.y * s, a.z * s}; }
};
f32 dot(V3 a, V3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
V3 to_v3(IVec3 p) {
    return {static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z)};
}
i32 round_i(f32 v) {
    return static_cast<i32>(std::floor(v + 0.5f));
}

// Voxels of `box` before the dab, with a margin on every side; reads outside return empty.
struct Patch {
    IBox box;  // may be written
    IBox read; // box + margin
    IVec3 size;
    std::vector<u16> old;
    std::vector<u16> now; // same layout as `old`, only `box` is written back

    void load(const voxel::Volume& v, IBox b, i32 margin) {
        box = b;
        read = {b.min - IVec3{margin, margin, margin}, b.max + IVec3{margin, margin, margin}};
        size = read.size();
        old.resize(static_cast<usize>(read.volume()));
        v.read_box(read, old.data());
        now = old;
    }
    usize index(IVec3 p) const {
        return static_cast<usize>(p.x - read.min.x) +
               static_cast<usize>(size.x) *
                   (static_cast<usize>(p.z - read.min.z) +
                    static_cast<usize>(size.z) * static_cast<usize>(p.y - read.min.y));
    }
    u16 at(IVec3 p) const { return read.contains(p) ? old[index(p)] : u16{0}; }
    u16 at(V3 p) const { return at(IVec3{round_i(p.x), round_i(p.y), round_i(p.z)}); }
    template <class F> void each(F&& fn) { // fn(p, old value, &new value)
        for (i32 y = box.min.y; y <= box.max.y; ++y) {
            for (i32 z = box.min.z; z <= box.max.z; ++z) {
                usize i = index({box.min.x, y, z});
                for (i32 x = box.min.x; x <= box.max.x; ++x, ++i) {
                    fn(IVec3{x, y, z}, old[i], now[i]);
                }
            }
        }
    }
    u64 store(voxel::Volume& v) const {
        return v.apply_box(box, false, [&](IVec3 p, u16) { return now[index(p)]; });
    }
};

// Offsets of a ball ordered by distance: the search for the nearest coloured voxel.
const std::vector<IVec3>& near_offsets() {
    static const std::vector<IVec3> offsets = [] { // constant table
        std::vector<IVec3> o;
        constexpr i32 r = 9;
        for (i32 y = -r; y <= r; ++y) {
            for (i32 z = -r; z <= r; ++z) {
                for (i32 x = -r; x <= r; ++x) {
                    if (x * x + y * y + z * z <= r * r) {
                        o.push_back({x, y, z});
                    }
                }
            }
        }
        std::stable_sort(o.begin(), o.end(), [](IVec3 a, IVec3 b) {
            return a.x * a.x + a.y * a.y + a.z * a.z < b.x * b.x + b.y * b.y + b.z * b.z;
        });
        return o;
    }();
    return offsets;
}

struct Dab {
    Patch& patch;
    const SculptDesc& desc;
    V3 c;             // centre
    V3 n;             // surface normal (unit length)
    f32 phase = 0.5f; // rounding threshold of this dab

    f32 falloff(f32 dist2) const { // 1 in the centre, 0 at the radius, smooth
        const f32 t = 1.0f - dist2 / (desc.radius * desc.radius);
        return t > 0 ? t * t : 0.0f;
    }
    // Weight by the distance from the axis through the centre along the normal, so that a mound
    // keeps its profile while it grows out of the ball.
    f32 weight(V3 d) const {
        const f32 h = dot(d, n);
        return falloff(std::max(0.0f, dot(d, d) - h * h));
    }
    i32 steps(f32 amount) const { return static_cast<i32>(std::floor(amount + phase)); }
    u16 fill_color(IVec3 p) const {
        if (desc.color != 0) {
            return desc.color;
        }
        for (const IVec3 o : near_offsets()) {
            if (const u16 v = patch.at(p + o)) {
                return v;
            }
        }
        return 0; // nothing near: do not invent material
    }

    bool estimate_normal() { // false: no direction, up is used
        // Points from the solid half of the neighbourhood to the empty one.
        const i32 r = std::clamp(static_cast<i32>(desc.radius), 2, 8);
        const IVec3 ci{round_i(c.x), round_i(c.y), round_i(c.z)};
        i64 sx = 0, sy = 0, sz = 0;
        for (i32 y = -r; y <= r; ++y) {
            for (i32 z = -r; z <= r; ++z) {
                for (i32 x = -r; x <= r; ++x) {
                    if (x * x + y * y + z * z <= r * r && patch.at(ci + IVec3{x, y, z}) != 0) {
                        sx -= x;
                        sy -= y;
                        sz -= z;
                    }
                }
            }
        }
        const V3 s{static_cast<f32>(sx), static_cast<f32>(sy), static_cast<f32>(sz)};
        const f32 len = std::sqrt(dot(s, s));
        n = len < 1.0f ? V3{0, 1, 0} : s * (1.0f / len);
        return len >= 1.0f;
    }

    // Moves the surface along the normal by up to `amount` voxels; `sharp` narrows the falloff.
    void displace(f32 amount, bool sharp) {
        patch.each([&](IVec3 p, u16 old, u16& now) {
            const V3 d = to_v3(p) - c;
            f32 w = weight(d);
            w = sharp ? w * w : w;
            const i32 k = steps(std::abs(amount) * w);
            if (w <= 0 || k <= 0) {
                return;
            }
            const V3 q = to_v3(p);
            if (amount > 0 && old == 0) {
                for (i32 j = 1; j <= k; ++j) {
                    if (const u16 src = patch.at(q - n * static_cast<f32>(j))) {
                        now = desc.color != 0 ? desc.color : src;
                        return;
                    }
                }
            } else if (amount < 0 && old != 0) {
                for (i32 j = 1; j <= k; ++j) {
                    if (patch.at(q + n * static_cast<f32>(j)) == 0) {
                        now = 0;
                        return;
                    }
                }
            }
        });
    }

    // Mean height of the surface under the brush, measured from the centre along the normal.
    f32 surface_height() const {
        constexpr IVec3 kDirs[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
        f64 sum = 0;
        u64 count = 0;
        patch.each([&](IVec3 p, u16 old, u16&) {
            const V3 d = to_v3(p) - c;
            if (old == 0 || dot(d, d) > desc.radius * desc.radius) {
                return;
            }
            for (const IVec3 dir : kDirs) { // faces that look along the normal, not the back side
                if (dot(to_v3(dir), n) > 0.5f && patch.at(p + dir) == 0) {
                    sum += static_cast<f64>(dot(d, n));
                    ++count;
                    return;
                }
            }
        });
        return count == 0 ? 0.0f : static_cast<f32>(sum / static_cast<f64>(count));
    }

    // Clay: a flat layer on top of the mean surface; dents under it fill up.
    void clay(f32 amount) {
        const f32 h0 = surface_height();
        const i32 reach = static_cast<i32>(std::ceil(desc.radius));
        patch.each([&](IVec3 p, u16 old, u16& now) {
            const V3 d = to_v3(p) - c;
            const f32 w = weight(d);
            const i32 k = steps(std::abs(amount) * std::min(1.0f, w * 2.0f)); // flatter than draw
            if (w <= 0 || k <= 0) {
                return;
            }
            const f32 h = dot(d, n) - h0;
            const V3 q = to_v3(p);
            if (amount > 0 && old == 0 && h <= static_cast<f32>(k) + 0.25f) {
                for (i32 j = 1; j <= reach; ++j) {
                    if (const u16 src = patch.at(q - n * static_cast<f32>(j))) {
                        now = desc.color != 0 ? desc.color : src;
                        return;
                    }
                }
            } else if (amount < 0 && old != 0 && h >= 0.75f - static_cast<f32>(k)) {
                for (i32 j = 1; j <= reach; ++j) {
                    if (patch.at(q + n * static_cast<f32>(j)) == 0) {
                        now = 0;
                        return;
                    }
                }
            }
        });
    }

    // Flatten: layers above the mean surface come off, dents below it fill, `amount` layers a dab.
    void flatten(f32 amount) {
        const f32 h0 = surface_height();
        patch.each([&](IVec3 p, u16 old, u16& now) {
            const V3 d = to_v3(p) - c;
            const f32 w = weight(d);
            const i32 k = steps(std::abs(amount) * std::min(1.0f, w * 2.0f));
            if (w <= 0 || k <= 0) {
                return;
            }
            const f32 h = dot(d, n) - h0;
            const V3 q = to_v3(p);
            if (old != 0 && h > 0.5f) {
                for (i32 j = 1; j <= k; ++j) {
                    if (patch.at(q + n * static_cast<f32>(j)) == 0) {
                        now = 0;
                        return;
                    }
                }
            } else if (old == 0 && h < 0.0f) {
                for (i32 j = 1; j <= k; ++j) {
                    if (const u16 src = patch.at(q - n * static_cast<f32>(j))) {
                        now = desc.color != 0 ? desc.color : src;
                        return;
                    }
                }
            }
        });
    }

    // Grows (or shrinks) the surface in every direction: distance to the nearest voxel of the other
    // kind, exact up to the reach of the brush.
    void inflate(f32 amount) {
        const i32 reach = steps(std::abs(amount));
        if (reach <= 0) {
            return;
        }
        const bool grow = amount > 0;
        constexpr i32 kFar = 1 << 20;
        const usize count = patch.old.size();
        std::vector<i32> dist(count), line;
        for (usize i = 0; i < count; ++i) {
            dist[i] = (patch.old[i] != 0) == grow ? 0 : kFar;
        }
        const usize sx = static_cast<usize>(patch.size.x), sz = static_cast<usize>(patch.size.z);
        const usize stride[3] = {1, sx * sz, sx};
        const i32 len[3] = {patch.size.x, patch.size.y, patch.size.z};
        for (i32 axis = 0; axis < 3; ++axis) {
            const usize st = stride[axis];
            const i32 n_line = len[axis];
            line.resize(static_cast<usize>(n_line));
            for (usize l = 0; l < count / static_cast<usize>(n_line); ++l) {
                const usize start = l / st * (st * static_cast<usize>(n_line)) + l % st;
                bool any = false;
                for (i32 i = 0; i < n_line; ++i) {
                    line[static_cast<usize>(i)] = dist[start + st * static_cast<usize>(i)];
                    any |= line[static_cast<usize>(i)] < kFar;
                }
                if (!any) {
                    continue;
                }
                for (i32 i = 0; i < n_line; ++i) {
                    i32 best = line[static_cast<usize>(i)];
                    const i32 lo = std::max(0, i - reach), hi = std::min(n_line - 1, i + reach);
                    for (i32 j = lo; j <= hi && best > 0; ++j) {
                        best = std::min(best, line[static_cast<usize>(j)] + (i - j) * (i - j));
                    }
                    dist[start + st * static_cast<usize>(i)] = best;
                }
            }
        }
        patch.each([&](IVec3 p, u16 old, u16& now) {
            if ((old != 0) == grow) {
                return;
            }
            const V3 d = to_v3(p) - c;
            const i32 k = steps(std::abs(amount) * falloff(dot(d, d)));
            if (k > 0 && dist[patch.index(p)] <= k * k) {
                now = grow ? fill_color(p) : u16{0};
            }
        });
    }

    // Majority filter: a voxel stays (or appears) if more than half of its neighbourhood is solid.
    void smooth(f32 passes) {
        const i32 count = std::clamp(round_i(std::abs(passes)), 1, 8);
        const i32 r = desc.radius >= 10.0f ? 2 : 1;
        const i32 side = 2 * r + 1;
        const i32 half = side * side * side / 2;
        const usize total = patch.old.size();
        std::vector<i32> a(total), b(total);
        std::vector<u8> solid(total);
        for (usize i = 0; i < total; ++i) {
            solid[i] = patch.old[i] != 0;
        }
        const usize sx = static_cast<usize>(patch.size.x), sz = static_cast<usize>(patch.size.z);
        const usize stride[3] = {1, sx * sz, sx};
        const i32 len[3] = {patch.size.x, patch.size.y, patch.size.z};
        for (i32 pass = 0; pass < count; ++pass) {
            for (usize i = 0; i < total; ++i) {
                a[i] = solid[i];
            }
            for (i32 axis = 0; axis < 3; ++axis) { // separable box sum
                std::fill(b.begin(), b.end(), 0);
                const usize st = stride[axis];
                const usize block = st * static_cast<usize>(len[axis]);
                for (i32 o = -r; o <= r; ++o) {
                    const usize shift = st * static_cast<usize>(std::abs(o));
                    for (usize base = 0; base < total; base += block) {
                        for (usize i = 0; i + shift < block; ++i) {
                            if (o >= 0) {
                                b[base + i] += a[base + i + shift];
                            } else {
                                b[base + i + shift] += a[base + i];
                            }
                        }
                    }
                }
                std::swap(a, b);
            }
            // The brush fades by making fewer passes towards its edge.
            for (i32 y = patch.box.min.y; y <= patch.box.max.y; ++y) {
                for (i32 z = patch.box.min.z; z <= patch.box.max.z; ++z) {
                    for (i32 x = patch.box.min.x; x <= patch.box.max.x; ++x) {
                        const V3 d = to_v3({x, y, z}) - c;
                        const f32 w = falloff(dot(d, d));
                        if (w > 0 && w * 2.0f * static_cast<f32>(count) > static_cast<f32>(pass)) {
                            const usize i = patch.index({x, y, z});
                            solid[i] = a[i] > half;
                        }
                    }
                }
            }
        }
        patch.each([&](IVec3 p, u16 old, u16& now) {
            const bool s = solid[patch.index(p)] != 0;
            if (s != (old != 0)) {
                now = s ? fill_color(p) : u16{0};
            }
        });
    }

    // Pulls material towards the axis through the centre (negative: pushes it away).
    void pinch(f32 amount) {
        patch.each([&](IVec3 p, u16, u16& now) {
            const V3 d = to_v3(p) - c;
            const f32 w = weight(d);
            if (w <= 0) {
                return;
            }
            const V3 lateral = d - n * dot(d, n);
            // At half a radius the shift is `amount` voxels.
            const f32 k = std::max(-0.75f, 2.0f * amount * w / desc.radius);
            now = patch.at(to_v3(p) + lateral * k);
        });
    }

    // Pulls the voxels at `c` to `end`; the surroundings follow with the falloff around the path.
    void grab(V3 end) {
        const V3 move = end - c;
        const f32 len2 = dot(move, move);
        // Pulled out of the surface, the material stretches (a thin wall does not tear); pushed in or
        // aside, it moves.
        const bool stretch = dot(move, n) > 0.5f * std::sqrt(len2);
        patch.each([&](IVec3 p, u16, u16& now) {
            const V3 d = to_v3(p) - c;
            const f32 t = len2 > 0 ? std::clamp(dot(d, move) / len2, 0.0f, 1.0f) : 0.0f;
            const V3 off = d - move * t;
            const f32 w = falloff(dot(off, off));
            if (w > 0) {
                now = patch.at(to_v3(p) - move * (stretch ? std::min(t, w) : w));
            }
        });
    }
};

// 1/2, 1/4, 3/4, 1/8, ...: evenly spread rounding thresholds.
f32 dab_phase(u32 i) {
    f32 v = 0, f = 0.5f;
    for (u32 k = i % 64 + 1; k > 0; k >>= 1, f *= 0.5f) {
        v += (k & 1u) ? f : 0.0f;
    }
    return v;
}

} // namespace

bool parse_sculpt_brush(std::string_view s, SculptBrush* out) {
    for (usize i = 0; i < std::size(kNames); ++i) {
        if (s == kNames[i]) {
            *out = static_cast<SculptBrush>(i);
            return true;
        }
    }
    return false;
}

const char* sculpt_brush_name(SculptBrush b) {
    return kNames[static_cast<usize>(b)];
}

void sculpt_dabs(const IVec3* points, usize count, f32 radius, std::vector<IVec3>* out) {
    out->clear();
    const f32 spacing = std::max(1.0f, radius * 0.5f);
    for (usize i = 0; i < count; ++i) {
        if (i > 0) {
            const V3 a = to_v3(points[i - 1]), d = to_v3(points[i]) - a;
            const i32 steps = static_cast<i32>(std::sqrt(dot(d, d)) / spacing);
            for (i32 k = 1; k < steps; ++k) {
                const V3 p = a + d * (static_cast<f32>(k) / static_cast<f32>(steps));
                out->push_back({round_i(p.x), round_i(p.y), round_i(p.z)});
            }
        }
        out->push_back(points[i]);
    }
}

IBox sculpt_box(IVec3 a, IVec3 b, f32 radius) {
    const i32 r = static_cast<i32>(std::ceil(radius));
    return {min3(a, b) - IVec3{r, r, r}, max3(a, b) + IVec3{r, r, r}};
}

bool sculpt_normal(const voxel::Volume& v, IVec3 p, f32 radius, f32 out[3]) {
    Patch patch;
    SculptDesc desc;
    desc.radius = std::clamp(radius, 2.0f, 8.0f);
    patch.load(v, sculpt_box(p, p, desc.radius), 0);
    Dab dab{patch, desc, to_v3(p), {0, 1, 0}};
    const bool ok = dab.estimate_normal();
    out[0] = dab.n.x;
    out[1] = dab.n.y;
    out[2] = dab.n.z;
    return ok;
}

u64 sculpt_stroke(voxel::Volume& v, const IVec3* points, usize count, const SculptDesc& desc) {
    if (count == 0) {
        return 0;
    }
    Patch patch;
    const V3 given{desc.normal[0], desc.normal[1], desc.normal[2]};
    if (desc.brush == SculptBrush::Grab) {
        const IVec3 a = points[0], b = points[count - 1];
        const IVec3 move{std::abs(b.x - a.x), std::abs(b.y - a.y), std::abs(b.z - a.z)};
        patch.load(v, sculpt_box(a, b, desc.radius), std::max({move.x, move.y, move.z}) + 1);
        V3 n = given;
        if (!desc.has_normal) {
            f32 est[3];
            sculpt_normal(v, a, desc.radius, est);
            n = {est[0], est[1], est[2]};
        }
        Dab{patch, desc, to_v3(a), n, 0.5f}.grab(to_v3(b));
        return patch.store(v);
    }
    std::vector<IVec3> dabs;
    sculpt_dabs(points, count, desc.radius, &dabs);
    const i32 margin = static_cast<i32>(std::ceil(std::abs(desc.strength))) + 3;
    // Normals come from the surface before the stroke: otherwise every dab would lean away from the
    // bump its predecessor has just made.
    std::vector<V3> normals(dabs.size(), given);
    if (!desc.has_normal && desc.brush != SculptBrush::Smooth && desc.brush != SculptBrush::Inflate) {
        for (usize i = 0; i < dabs.size(); ++i) {
            f32 n[3];
            sculpt_normal(v, dabs[i], desc.radius, n);
            normals[i] = {n[0], n[1], n[2]};
        }
    }
    u64 changed = 0;
    for (usize i = 0; i < dabs.size(); ++i) {
        patch.load(v, sculpt_box(dabs[i], dabs[i], desc.radius), margin);
        Dab dab{patch, desc, to_v3(dabs[i]), normals[i], dab_phase(desc.first_dab + static_cast<u32>(i))};
        switch (desc.brush) {
        case SculptBrush::Draw:
            dab.displace(desc.strength, false);
            break;
        case SculptBrush::Clay:
            dab.clay(desc.strength);
            break;
        case SculptBrush::Smooth:
            dab.smooth(desc.strength);
            break;
        case SculptBrush::Flatten:
            dab.flatten(desc.strength);
            break;
        case SculptBrush::Inflate:
            dab.inflate(desc.strength);
            break;
        case SculptBrush::Pinch:
            dab.pinch(desc.strength);
            break;
        case SculptBrush::Crease: // a groove with its edges drawn together
            dab.displace(-desc.strength, true);
            patch.old = patch.now;
            dab.pinch(desc.strength * 0.5f);
            break;
        default:
            break;
        }
        changed += patch.store(v);
    }
    return changed;
}

} // namespace vf::model
