#include "model/modifiers.h"

#include "core/noise.h"
#include "jobs/pool.h"
#include "model/model.h"
#include "voxel/volume.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <iterator>
#include <map>
#include <vector>

namespace vf::model {
namespace {

using voxel::Brick;
using voxel::kBrickMask;
using voxel::kBrickSize;
using voxel::kBrickVolume;
using voxel::Volume;

// ---- the table of types ----

constexpr const char* kAxis = "x|y|z";
constexpr const char* kSides = "+x|-x|+y|-y|+z|-z";
constexpr f64 kCoord = 65536;

constexpr ParamDesc kMirror[] = {
    {"axis", ParamKind::Choice, {0}, 0, 2, kAxis, "axis across the mirror plane"},
    {"at",
     ParamKind::Number,
     {0},
     -kCoord,
     kCoord,
     nullptr,
     "plane coordinate, a multiple of 0.5: 0 is the face between voxels -1 and 0, 0.5 the middle of voxel 0"},
    {"source",
     ParamKind::Choice,
     {0},
     0,
     2,
     "both|positive|negative",
     "both: the part and its reflection together; positive or negative: keep that side and mirror it"},
};
constexpr ParamDesc kArray[] = {
    {"count", ParamKind::Int, {3}, 1, 256, nullptr, "number of copies including the original"},
    {"step", ParamKind::IntVec, {8, 0, 0}, -kCoord, kCoord, nullptr, "shift of each next copy, voxels"},
};
constexpr ParamDesc kRadial[] = {
    {"count", ParamKind::Int, {6}, 1, 64, nullptr, "number of copies including the original"},
    {"axis", ParamKind::Choice, {1}, 0, 2, kAxis, "axis of rotation"},
    {"center",
     ParamKind::NumVec,
     {0, 0, 0},
     -kCoord,
     kCoord,
     nullptr,
     "point on the axis (0 is the corner of voxel 0, 0.5 its middle)"},
    {"degrees",
     ParamKind::Number,
     {360},
     -360,
     360,
     nullptr,
     "360: copies evenly around the circle; less: from the original to this angle"},
};
constexpr ParamDesc kBoolean[] = {
    {"part",
     ParamKind::Part,
     {0},
     0,
     4294967295.0,
     nullptr,
     "the other part (hide it if it is only a tool)",
     true},
    {"op",
     ParamKind::Choice,
     {1},
     0,
     2,
     "union|difference|intersection",
     "union: add the other part; difference: cut it out; intersection: keep the common voxels"},
};
constexpr ParamDesc kHollow[] = {
    {"thickness", ParamKind::Int, {1}, 1, 16, nullptr, "wall thickness, voxels"},
    {"open", ParamKind::Choice, {0}, 0, 6, "none|+x|-x|+y|-y|+z|-z", "side left without a wall (a cup: +y)"},
};
constexpr ParamDesc kThicken[] = {
    {"amount", ParamKind::Int, {1}, -16, 16, nullptr, "voxels to grow; negative: shrink"},
    {"shape", ParamKind::Choice, {0}, 0, 2, "sphere|cube|cross", "rounded, square or diamond corners"},
    {"color", ParamKind::Color, {0}, 0, 65534, nullptr, "colour of the added voxels; 0: the nearest one"},
};
constexpr ParamDesc kSmooth[] = {
    {"radius", ParamKind::Int, {1}, 1, 4, nullptr, "size of the neighbourhood a voxel is decided by"},
    {"iterations", ParamKind::Int, {1}, 1, 8, nullptr, "how many times to repeat"},
};
constexpr ParamDesc kNoise[] = {
    {"amount", ParamKind::Int, {2}, 1, 16, nullptr, "largest displacement of the surface, voxels"},
    {"scale", ParamKind::Int, {12}, 2, 1024, nullptr, "size of the bumps, voxels"},
    {"seed", ParamKind::Int, {0}, 0, 2147483647, nullptr, "another number, another pattern"},
    {"direction", ParamKind::Choice, {0}, 0, 2, "both|out|in", "where the surface may move"},
};
constexpr ParamDesc kTwist[] = {
    {"axis", ParamKind::Choice, {1}, 0, 2, kAxis, "axis to twist around, through the middle of the part"},
    {"degrees", ParamKind::Number, {90}, -3600, 3600, nullptr, "turn from the low end to the high end"},
};
constexpr ParamDesc kBend[] = {
    {"axis", ParamKind::Choice, {1}, 0, 2, kAxis, "axis along the part; its low end stays in place"},
    {"toward", ParamKind::Choice, {0}, 0, 5, kSides, "side the high end bends to (not along the axis)"},
    {"degrees", ParamKind::Number, {45}, 0, 360, nullptr, "angle of the arc"},
};
constexpr ParamDesc kTaper[] = {
    {"axis", ParamKind::Choice, {1}, 0, 2, kAxis, "axis along which the size changes"},
    {"scale", ParamKind::Number, {0.5}, 0, 8, nullptr, "size at the high end relative to the low end"},
};
constexpr ParamDesc kRecolor[] = {
    {"from", ParamKind::Color, {0}, 0, 65534, nullptr, "colour to replace; 0: every colour"},
    {"to", ParamKind::Color, {1}, 1, 65534, nullptr, "new colour", true},
};

constexpr ModifierInfo kInfo[] = {
    {"mirror", "Reflects the part across a plane.", kMirror},
    {"array", "Repeats the part in a row.", kArray},
    {"radial", "Repeats the part around an axis; quarter turns are exact.", kRadial},
    {"boolean", "Adds, cuts out or intersects another part.", kBoolean},
    {"hollow", "Removes the inside and leaves walls.", kHollow},
    {"thicken", "Grows or shrinks the part (outline, erode, dilate).", kThicken},
    {"smooth", "Rounds corners and removes single voxels (majority of the neighbours).", kSmooth},
    {"noise", "Moves the surface in and out by noise.", kNoise},
    {"twist", "Twists the part around an axis.", kTwist},
    {"bend", "Bends the part into an arc.", kBend},
    {"taper", "Narrows or widens the part along an axis.", kTaper},
    {"recolor", "Replaces a colour.", kRecolor},
};
static_assert(std::size(kInfo) == static_cast<usize>(ModifierType::Count));

// ---- helpers ----

i32& comp(IVec3& p, i32 axis) {
    return axis == 0 ? p.x : axis == 1 ? p.y : p.z;
}
i32 comp(const IVec3& p, i32 axis) {
    return axis == 0 ? p.x : axis == 1 ? p.y : p.z;
}

IBox brick_box(IVec3 b) {
    const IVec3 o{b.x * kBrickSize, b.y * kBrickSize, b.z * kBrickSize};
    return {o, o + IVec3{kBrickMask, kBrickMask, kBrickMask}};
}

IVec3 local_point(u32 i) { // of a brick, inverse of voxel::local_index
    return {static_cast<i32>(i & 31), static_cast<i32>(i >> 10), static_cast<i32>((i >> 5) & 31)};
}

bool in_model_range(const IBox& b) {
    constexpr i32 kLo = -kModelCoordLimit, kHi = kModelCoordLimit;
    return b.min.x >= kLo && b.min.y >= kLo && b.min.z >= kLo && b.max.x < kHi && b.max.y < kHi &&
           b.max.z < kHi;
}

bool range_error(std::string* error) {
    *error = "the result would leave the model coordinate range";
    return false;
}

bool size_error(std::string* error) {
    *error = std::format("the result would span more than {} bricks of 32^3 voxels", kMaxResultBricks);
    return false;
}

u64 bricks_in(const IBox& b) {
    const IVec3 a = voxel::brick_of(b.min), z = voxel::brick_of(b.max);
    return static_cast<u64>(z.x - a.x + 1) * static_cast<u64>(z.y - a.y + 1) *
           static_cast<u64>(z.z - a.z + 1);
}

template <class F> void each_brick(const IBox& b, F&& fn) {
    const IVec3 a = voxel::brick_of(b.min), z = voxel::brick_of(b.max);
    for (i32 y = a.y; y <= z.y; ++y) {
        for (i32 zz = a.z; zz <= z.z; ++zz) {
            for (i32 x = a.x; x <= z.x; ++x) {
                fn(IVec3{x, y, zz});
            }
        }
    }
}

void sort_unique(std::vector<u64>& keys) {
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
}

std::vector<u64> brick_keys(const Volume& v) {
    std::vector<u64> keys;
    for (const IVec3 b : v.sorted_bricks()) {
        keys.push_back(voxel::brick_key(b));
    }
    return keys;
}

// Voxels only: a plain copy would take the journal and the change tracking along.
void copy_voxels(const Volume& from, Volume* to) {
    for (const IVec3 b : from.sorted_bricks()) {
        to->put_brick(b, *from.find_brick(b));
    }
}

// The bricks of `v` and their neighbours: where an operation reaching up to one brick can write.
std::vector<u64> grown_keys(const Volume& v) {
    std::vector<u64> keys;
    for (const IVec3 b : v.sorted_bricks()) {
        each_brick({brick_box(b + IVec3{-1, -1, -1}).min, brick_box(b + IVec3{1, 1, 1}).max},
                   [&](IVec3 n) { keys.push_back(voxel::brick_key(n)); });
    }
    sort_unique(keys);
    return keys;
}

// Computes the output bricks `keys` in parallel: fn(index, brick, Brick* result, scratch). Each
// thread chunk owns a scratch; results are stored in key order, so threads do not matter.
struct Scratch {
    std::vector<u16> values = std::vector<u16>(kBrickVolume);
    std::vector<u16> a, b;
    std::vector<u16> near_dist, near_value;
    std::vector<u16> pass_dist, pass_value;
    std::vector<u8> m0, m1;
};

template <class F> void run_bricks(const std::vector<u64>& keys, jobs::Pool* pool, Volume* out, F&& fn) {
    const u32 count = static_cast<u32>(keys.size());
    if (count == 0) {
        return;
    }
    std::vector<Brick> results(count);
    struct Ctx {
        const std::vector<u64>* keys;
        Brick* results;
        std::remove_reference_t<F>* fn;
    } ctx{&keys, results.data(), &fn};
    const auto run = [](u32 begin, u32 end, void* user) {
        const Ctx& c = *static_cast<const Ctx*>(user);
        Scratch s;
        for (u32 i = begin; i < end; ++i) {
            (*c.fn)(i, voxel::brick_from_key((*c.keys)[i]), &c.results[i], s);
        }
    };
    if (pool) {
        const u32 grain = std::max(1u, count / (pool->thread_count() * 4));
        pool->parallel_for(count, grain, run, &ctx);
    } else {
        run(0, count, &ctx);
    }
    for (u32 i = 0; i < count; ++i) {
        if (!results[i].empty()) {
            out->put_brick(voxel::brick_from_key(keys[i]), std::move(results[i]));
        }
    }
}

// The brick and its 26 neighbours have no empty voxel: neighbourhood operations see only inside.
bool deep_inside(const Volume& v, IVec3 b) {
    for (i32 y = -1; y <= 1; ++y) {
        for (i32 z = -1; z <= 1; ++z) {
            for (i32 x = -1; x <= 1; ++x) {
                const Brick* n = v.find_brick(b + IVec3{x, y, z});
                if (!n || n->count_nonzero() != kBrickVolume) {
                    return false;
                }
            }
        }
    }
    return true;
}

// Voxels of a brick with a border of `r`: X fastest, then Z, then Y.
struct Padded {
    i32 r, n;                             // border, side
    usize at(i32 x, i32 y, i32 z) const { // local brick coordinates, -r .. 31 + r
        return static_cast<usize>(x + r) +
               static_cast<usize>(n) *
                   (static_cast<usize>(z + r) + static_cast<usize>(n) * static_cast<usize>(y + r));
    }
};

bool any_solid(const std::vector<u16>& values) {
    return std::any_of(values.begin(), values.end(), [](u16 v) { return v != 0; });
}

Padded read_padded(const Volume& v, IVec3 b, i32 r, std::vector<u16>* out) {
    const Padded p{r, kBrickSize + 2 * r};
    out->resize(static_cast<usize>(p.n) * static_cast<usize>(p.n) * static_cast<usize>(p.n));
    const IBox box = brick_box(b);
    v.read_box({box.min - IVec3{r, r, r}, box.max + IVec3{r, r, r}}, out->data());
    return p;
}

// ---- distance to the nearest voxel of a kind ----

enum Shape : i32 { kSphere, kCube, kCross };

u32 combine(i32 shape, u32 d, i32 k) {
    const u32 a = static_cast<u32>(k < 0 ? -k : k);
    return shape == kSphere ? d + a * a : shape == kCube ? std::max(d, a) : d + a;
}
u32 reach(i32 shape, i32 r) { // sphere: distances are squared; r + 1/2 gives rounder small balls
    return static_cast<u32>(shape == kSphere ? r * r + r : r);
}

constexpr u16 kFar = 0x7FFF; // sums with it still fit into 16 bits

// For every voxel of the brick: the distance (metric of `shape`, up to reach(r); kFar beyond it) to
// the nearest solid (or empty) voxel of `src`, and that voxel's value. One pass per axis; equal
// distances take the smallest offset, checked in the order 0, -1, +1, -2, ...
void nearest(const std::vector<u16>& src, Padded p, bool solid, i32 shape, Scratch& s,
             std::vector<u16>* dist_out, std::vector<u16>* value_out) {
    const i32 r = p.r, n = p.n;
    const u16 limit = static_cast<u16>(reach(shape, r));
    // X: inner columns of every row.
    const usize row = kBrickSize;
    std::vector<u16>&dx = s.near_dist, &vx = s.near_value;
    dx.resize(row * static_cast<usize>(n) * static_cast<usize>(n));
    vx.resize(dx.size());
    for (i32 y = 0; y < n; ++y) {
        for (i32 z = 0; z < n; ++z) {
            const u16* line = src.data() + static_cast<usize>(n) * (static_cast<usize>(y) * n + z);
            u16* d = dx.data() + row * (static_cast<usize>(y) * n + z);
            u16* v = vx.data() + row * (static_cast<usize>(y) * n + z);
            i32 left = -1 - r; // the last voxel of the kind to the left (line coordinates)
            for (i32 x = 0; x < r; ++x) {
                left = (line[x] != 0) == solid ? x : left;
            }
            for (i32 x = 0; x < kBrickSize; ++x) {
                const i32 at = x + r;
                left = (line[at] != 0) == solid ? at : left;
                const i32 k = at - left;
                d[x] = k <= r ? static_cast<u16>(combine(shape, 0, k)) : kFar;
                v[x] = k <= r ? line[left] : u16{0};
            }
            i32 right = n + r;
            for (i32 x = n - 1; x >= r + kBrickSize; --x) {
                right = (line[x] != 0) == solid ? x : right;
            }
            for (i32 x = kBrickSize - 1; x >= 0; --x) {
                const i32 at = x + r;
                right = (line[at] != 0) == solid ? at : right;
                const i32 k = right - at;
                if (k <= r && combine(shape, 0, k) < d[x]) { // equal distances keep the left one
                    d[x] = static_cast<u16>(combine(shape, 0, k));
                    v[x] = line[right];
                }
            }
        }
    }
    // Z, then Y: the best of the lines within r. Whole rows at a time: the compiler vectorises this.
    const auto pass = [&](const u16* sd, const u16* sv, usize stride, u16* dd, u16* dv) {
        std::copy_n(sd, row, dd);
        std::copy_n(sv, row, dv);
        for (i32 k = 1; k <= r; ++k) {
            for (const i32 q : {-k, k}) {
                const std::ptrdiff_t at = q * static_cast<std::ptrdiff_t>(stride);
                const u16 *d = sd + at, *v = sv + at;
                const u16 a = static_cast<u16>(shape == kSphere ? k * k : k);
                if (shape == kCube) {
                    for (usize x = 0; x < row; ++x) {
                        const u16 c = std::max(d[x], a);
                        dv[x] = c < dd[x] ? v[x] : dv[x];
                        dd[x] = c < dd[x] ? c : dd[x];
                    }
                } else {
                    for (usize x = 0; x < row; ++x) {
                        const u16 c = static_cast<u16>(d[x] + a);
                        dv[x] = c < dd[x] ? v[x] : dv[x];
                        dd[x] = c < dd[x] ? c : dd[x];
                    }
                }
            }
        }
        for (usize x = 0; x < row; ++x) {
            dd[x] = dd[x] > limit ? kFar : dd[x];
        }
    };
    std::vector<u16>&dz = s.pass_dist, &vz = s.pass_value;
    dz.resize(row * row * static_cast<usize>(n));
    vz.resize(dz.size());
    for (i32 y = 0; y < n; ++y) {
        for (i32 z = 0; z < kBrickSize; ++z) {
            const usize from = row * (static_cast<usize>(y) * n + z + r),
                        to = row * (static_cast<usize>(y) * row + z);
            pass(dx.data() + from, vx.data() + from, row, dz.data() + to, vz.data() + to);
        }
    }
    dist_out->resize(kBrickVolume);
    value_out->resize(kBrickVolume);
    for (i32 y = 0; y < kBrickSize; ++y) {
        for (i32 z = 0; z < kBrickSize; ++z) {
            const usize from = row * (static_cast<usize>(y + r) * row + z),
                        to = row * (static_cast<usize>(y) * row + z);
            pass(dz.data() + from, vz.data() + from, row * row, dist_out->data() + to,
                 value_out->data() + to);
        }
    }
}

// ---- copies: mirror, array, boolean ----

bool mirror(const Volume& in, const Modifier& m, jobs::Pool* pool, Volume* out, std::string* error) {
    const i32 axis = m.integer(0);
    const i32 sum = static_cast<i32>(std::lround(m.num(1) * 2)) - 1; // q = sum - p
    const i32 side = m.integer(2);
    const auto flip = [&](IBox b) {
        const i32 lo = comp(b.min, axis), hi = comp(b.max, axis);
        comp(b.min, axis) = sum - hi;
        comp(b.max, axis) = sum - lo;
        return b;
    };
    if (!in_model_range(flip(in.bounds()))) {
        return range_error(error);
    }
    std::vector<u64> keys = brick_keys(in);
    const usize own = keys.size();
    for (usize i = 0; i < own; ++i) {
        each_brick(flip(brick_box(voxel::brick_from_key(keys[i]))),
                   [&](IVec3 b) { keys.push_back(voxel::brick_key(b)); });
    }
    sort_unique(keys);
    if (keys.size() > kMaxResultBricks) {
        return size_error(error);
    }
    run_bricks(keys, pool, out, [&](u32, IVec3 b, Brick* res, Scratch& s) {
        const IBox box = brick_box(b);
        s.a.resize(kBrickVolume);
        s.b.resize(kBrickVolume);
        in.read_box(box, s.a.data());
        in.read_box(flip(box), s.b.data());
        const i32 base = comp(box.min, axis);
        for (u32 i = 0; i < kBrickVolume; ++i) {
            IVec3 l = local_point(i);
            const i32 p = base + comp(l, axis);
            comp(l, axis) = kBrickMask - comp(l, axis);
            const u16 mine = s.a[i];
            const u16 other =
                s.b[voxel::local_index(static_cast<u32>(l.x), static_cast<u32>(l.y), static_cast<u32>(l.z))];
            const i32 where = 2 * p - sum; // > 0: the positive side of the plane, 0: on it
            if (side == 0 || where == 0) {
                s.values[i] = mine != 0 ? mine : other;
            } else {
                s.values[i] = (where > 0) == (side == 1) ? mine : other;
            }
        }
        res->assign(s.values.data());
    });
    return true;
}

// Output brick -> the copies that may reach it, in copy order (the first copy wins an overlap).
using CopyMap = std::map<u64, std::vector<u32>>;

bool add_copy(CopyMap& map, const IBox& box, u32 copy, u64* entries, std::string* error) {
    constexpr u64 kMaxEntries = 1u << 20;
    bool ok = true;
    each_brick(box, [&](IVec3 b) {
        if (!ok || map.size() > kMaxResultBricks || *entries > kMaxEntries) {
            ok = false;
            return;
        }
        std::vector<u32>& list = map[voxel::brick_key(b)];
        if (list.empty() || list.back() != copy) {
            list.push_back(copy);
            ++*entries;
        }
    });
    return ok || size_error(error);
}

void split_map(const CopyMap& map, std::vector<u64>* keys, std::vector<const std::vector<u32>*>* lists) {
    for (const auto& [key, list] : map) {
        keys->push_back(key);
        lists->push_back(&list);
    }
}

bool array(const Volume& in, const Modifier& m, jobs::Pool* pool, Volume* out, std::string* error) {
    const i32 count = m.integer(0);
    const IVec3 step = m.ivec(1);
    const auto shift = [&](u32 i) {
        const i32 k = static_cast<i32>(i);
        return IVec3{step.x * k, step.y * k, step.z * k};
    };
    const IBox bounds = in.bounds();
    const IVec3 last = shift(static_cast<u32>(count - 1));
    if (!in_model_range({bounds.min + last, bounds.max + last})) {
        return range_error(error);
    }
    CopyMap map;
    u64 entries = 0;
    const std::vector<IVec3> bricks = in.sorted_bricks();
    for (u32 i = 0; i < static_cast<u32>(count); ++i) {
        for (const IVec3 b : bricks) {
            const IBox box = brick_box(b);
            if (!add_copy(map, {box.min + shift(i), box.max + shift(i)}, i, &entries, error)) {
                return false;
            }
        }
    }
    std::vector<u64> keys;
    std::vector<const std::vector<u32>*> lists;
    split_map(map, &keys, &lists);
    run_bricks(keys, pool, out, [&](u32 index, IVec3 b, Brick* res, Scratch& s) {
        const IBox box = brick_box(b);
        s.a.resize(kBrickVolume);
        std::fill(s.values.begin(), s.values.end(), u16{0});
        for (const u32 copy : *lists[index]) {
            const IVec3 d = shift(copy);
            in.read_box({box.min - d, box.max - d}, s.a.data());
            for (u32 i = 0; i < kBrickVolume; ++i) {
                s.values[i] = s.values[i] != 0 ? s.values[i] : s.a[i];
            }
        }
        res->assign(s.values.data());
    });
    return true;
}

bool boolean(const Volume& in, const Modifier& m, const Volume* operand, IVec3 delta, jobs::Pool* pool,
             Volume* out, std::string* error) {
    if (!operand) {
        *error = "the other part is missing: set 'part'";
        return false;
    }
    const i32 op = m.integer(1);
    std::vector<u64> keys = brick_keys(in);
    if (op == 0) {
        const IBox b = operand->bounds();
        if (!b.empty() && !in_model_range({b.min - delta, b.max - delta})) {
            return range_error(error);
        }
        for (const IVec3 q : operand->sorted_bricks()) {
            const IBox box = brick_box(q);
            each_brick({box.min - delta, box.max - delta},
                       [&](IVec3 n) { keys.push_back(voxel::brick_key(n)); });
        }
        sort_unique(keys);
        if (keys.size() > kMaxResultBricks) {
            return size_error(error);
        }
    }
    run_bricks(keys, pool, out, [&](u32, IVec3 b, Brick* res, Scratch& s) {
        const IBox box = brick_box(b);
        const IBox there{box.min + delta, box.max + delta};
        const Brick* own = in.find_brick(b);
        bool touches = false;
        each_brick(there, [&](IVec3 n) { touches = touches || operand->find_brick(n); });
        if (!touches) {
            if (own && op != 2) {
                *res = *own;
            }
            return;
        }
        s.a.resize(kBrickVolume);
        s.b.resize(kBrickVolume);
        in.read_box(box, s.a.data());
        operand->read_box(there, s.b.data());
        for (u32 i = 0; i < kBrickVolume; ++i) {
            const u16 a = s.a[i], o = s.b[i];
            s.values[i] = op == 0 ? (a != 0 ? a : o) : (o != 0) == (op == 2) ? a : u16{0};
        }
        res->assign(s.values.data());
    });
    return true;
}

// ---- neighbourhood: hollow, thicken, noise, smooth ----

void hollow(const Volume& in, const Modifier& m, jobs::Pool* pool, Volume* out) {
    const i32 t = m.integer(0), open = m.integer(1);
    // A voxel is inside if the box of `t` voxels around it is solid; the open side is not looked at.
    i32 lo[3] = {-t, -t, -t}, hi[3] = {t, t, t};
    if (open > 0) {
        ((open - 1) % 2 == 0 ? hi : lo)[(open - 1) / 2] = 0;
    }
    run_bricks(brick_keys(in), pool, out, [&](u32, IVec3 b, Brick* res, Scratch& s) {
        if (deep_inside(in, b)) {
            return;
        }
        const Padded p = read_padded(in, b, t, &s.a);
        s.m0.resize(s.a.size());
        for (usize i = 0; i < s.a.size(); ++i) {
            s.m0[i] = s.a[i] != 0;
        }
        const usize stride[3] = {1, static_cast<usize>(p.n) * static_cast<usize>(p.n),
                                 static_cast<usize>(p.n)};
        // Separable: solid along X, then Z, then Y (each pass needs the border of the next ones).
        for (const i32 axis : {0, 2, 1}) {
            s.m1.assign(s.m0.size(), 0);
            const i32 oz = axis == 0 ? t : 0, oy = axis == 1 ? 0 : t;
            for (i32 y = -oy; y < kBrickSize + oy; ++y) {
                for (i32 z = -oz; z < kBrickSize + oz; ++z) {
                    const std::ptrdiff_t from = static_cast<std::ptrdiff_t>(p.at(0, y, z));
                    u8* all = s.m1.data() + from;
                    std::fill(all, all + kBrickSize, u8{1});
                    for (i32 k = lo[axis]; k <= hi[axis]; ++k) {
                        const u8* line = s.m0.data() + from + k * static_cast<std::ptrdiff_t>(stride[axis]);
                        for (i32 x = 0; x < kBrickSize; ++x) {
                            all[x] = static_cast<u8>(all[x] & line[x]);
                        }
                    }
                }
            }
            s.m0.swap(s.m1);
        }
        for (u32 i = 0; i < kBrickVolume; ++i) {
            const IVec3 l = local_point(i);
            const usize k = p.at(l.x, l.y, l.z);
            s.values[i] = s.m0[k] ? u16{0} : s.a[k];
        }
        res->assign(s.values.data());
    });
}

// Moves the surface by amount(p) voxels: outwards if positive, inwards if negative.
template <class F>
void displace(const Volume& in, i32 max_out, i32 max_in, i32 shape, u16 color, jobs::Pool* pool, Volume* out,
              F&& amount) {
    const i32 r = std::max(max_out, max_in);
    run_bricks(max_out > 0 ? grown_keys(in) : brick_keys(in), pool, out,
               [&](u32, IVec3 b, Brick* res, Scratch& s) {
                   if (deep_inside(in, b)) {
                       *res = *in.find_brick(b);
                       return;
                   }
                   const Padded p = read_padded(in, b, r, &s.a);
                   if (!any_solid(s.a)) {
                       return;
                   }
                   std::vector<u16> to_solid, value, to_empty, unused;
                   if (max_out > 0) {
                       nearest(s.a, p, true, shape, s, &to_solid, &value);
                   }
                   if (max_in > 0) {
                       nearest(s.a, p, false, shape, s, &to_empty, &unused);
                   }
                   const IVec3 origin = brick_box(b).min;
                   for (u32 i = 0; i < kBrickVolume; ++i) {
                       const IVec3 l = local_point(i);
                       const u16 old = s.a[p.at(l.x, l.y, l.z)];
                       u16 v = old;
                       if (old == 0 && max_out > 0 && to_solid[i] != kFar) {
                           const i32 a = amount(origin + l);
                           if (a > 0 && to_solid[i] <= reach(shape, a)) {
                               v = color != 0 ? color : value[i];
                           }
                       } else if (old != 0 && max_in > 0 && to_empty[i] != kFar) {
                           const i32 a = amount(origin + l);
                           if (a < 0 && to_empty[i] <= reach(shape, -a)) {
                               v = 0;
                           }
                       }
                       s.values[i] = v;
                   }
                   res->assign(s.values.data());
               });
}

void smooth_once(const Volume& in, i32 r, jobs::Pool* pool, Volume* out) {
    const i32 side = 2 * r + 1;
    const u32 total = static_cast<u32>(side * side * side);
    run_bricks(grown_keys(in), pool, out, [&](u32, IVec3 b, Brick* res, Scratch& s) {
        if (deep_inside(in, b)) {
            *res = *in.find_brick(b);
            return;
        }
        const Padded p = read_padded(in, b, r, &s.a);
        if (!any_solid(s.a)) {
            return;
        }
        const std::ptrdiff_t stride[3] = {1, static_cast<std::ptrdiff_t>(p.n) * p.n, p.n};
        s.near_dist.resize(s.a.size()); // solid voxels in the window, axis by axis
        for (usize i = 0; i < s.a.size(); ++i) {
            s.near_dist[i] = s.a[i] != 0;
        }
        for (const i32 axis : {0, 2, 1}) {
            s.pass_dist.assign(s.near_dist.size(), 0);
            const i32 oz = axis == 0 ? r : 0, oy = axis == 1 ? 0 : r;
            for (i32 y = -oy; y < kBrickSize + oy; ++y) {
                for (i32 z = -oz; z < kBrickSize + oz; ++z) {
                    const std::ptrdiff_t from = static_cast<std::ptrdiff_t>(p.at(0, y, z));
                    u16* sum = s.pass_dist.data() + from;
                    for (i32 k = -r; k <= r; ++k) {
                        const u16* line = s.near_dist.data() + from + k * stride[axis];
                        for (i32 x = 0; x < kBrickSize; ++x) {
                            sum[x] = static_cast<u16>(sum[x] + line[x]);
                        }
                    }
                }
            }
            s.near_dist.swap(s.pass_dist);
        }
        for (u32 i = 0; i < kBrickVolume; ++i) {
            const IVec3 l = local_point(i);
            const usize at = p.at(l.x, l.y, l.z);
            if (2u * s.near_dist[at] <= total) {
                s.values[i] = 0;
                continue;
            }
            if (s.a[at] != 0) {
                s.values[i] = s.a[at];
                continue;
            }
            // A filled hole takes the most common colour around it (the smallest index if equal).
            s.b.clear();
            for (i32 y = -r; y <= r; ++y) {
                for (i32 z = -r; z <= r; ++z) {
                    for (i32 x = -r; x <= r; ++x) {
                        if (const u16 v = s.a[p.at(l.x + x, l.y + y, l.z + z)]; v != 0) {
                            s.b.push_back(v);
                        }
                    }
                }
            }
            std::sort(s.b.begin(), s.b.end());
            u16 best = 0;
            usize best_n = 0;
            for (usize k = 0; k < s.b.size();) {
                usize e = k;
                while (e < s.b.size() && s.b[e] == s.b[k]) {
                    ++e;
                }
                if (e - k > best_n) {
                    best_n = e - k;
                    best = s.b[k];
                }
                k = e;
            }
            s.values[i] = best;
        }
        res->assign(s.values.data());
    });
}

// ---- resampling: radial, twist, bend, taper ----

struct Vec {
    f64 v[3];
};

// Reads voxels one by one, remembering the last brick.
struct Sampler {
    const Volume& volume;
    IBox bounds;
    IVec3 last{INT32_MIN, 0, 0};
    const Brick* brick = nullptr;

    u16 at(const Vec& p) {
        for (i32 k = 0; k < 3; ++k) { // also rejects NaN and values an int cannot hold
            if (!(p.v[k] >= comp(bounds.min, k) && p.v[k] < comp(bounds.max, k) + 1.0)) {
                return 0;
            }
        }
        // Truncation of a non-negative number is its floor, without a library call.
        const IVec3 q{bounds.min.x + static_cast<i32>(p.v[0] - bounds.min.x),
                      bounds.min.y + static_cast<i32>(p.v[1] - bounds.min.y),
                      bounds.min.z + static_cast<i32>(p.v[2] - bounds.min.z)};
        const IVec3 b = voxel::brick_of(q);
        if (!(b == last)) {
            last = b;
            brick = volume.find_brick(b);
        }
        return brick ? brick->get(voxel::local_index(static_cast<u32>(q.x & kBrickMask),
                                                     static_cast<u32>(q.y & kBrickMask),
                                                     static_cast<u32>(q.z & kBrickMask)))
                     : u16{0};
    }
};

Vec center_of(IVec3 p) {
    return {{p.x + 0.5, p.y + 0.5, p.z + 0.5}};
}

struct Extent { // of points
    f64 lo[3] = {1e30, 1e30, 1e30}, hi[3] = {-1e30, -1e30, -1e30};
    void add(const Vec& p) {
        for (i32 k = 0; k < 3; ++k) {
            lo[k] = std::min(lo[k], p.v[k]);
            hi[k] = std::max(hi[k], p.v[k]);
        }
    }
    bool box(IBox* out, std::string* error) const { // voxels touched, with a margin of rounding
        for (i32 k = 0; k < 3; ++k) {
            if (!(lo[k] > -kModelCoordLimit + 2.0 && hi[k] < kModelCoordLimit - 2.0)) {
                return range_error(error);
            }
            comp(out->min, k) = static_cast<i32>(std::floor(lo[k] + 1e-6));
            comp(out->max, k) = static_cast<i32>(std::ceil(hi[k] - 1e-6)) - 1;
            comp(out->max, k) = std::max(comp(out->max, k), comp(out->min, k));
        }
        return true;
    }
};

// Every output voxel of `box` takes the source voxel its centre comes from.
template <class F>
bool resample(const Volume& in, const IBox& box, jobs::Pool* pool, Volume* out, std::string* error,
              F&& inverse) {
    if (bricks_in(box) > kMaxResultBricks) {
        return size_error(error);
    }
    std::vector<u64> keys;
    each_brick(box, [&](IVec3 b) { keys.push_back(voxel::brick_key(b)); });
    sort_unique(keys);
    const IBox bounds = in.bounds();
    run_bricks(keys, pool, out, [&](u32, IVec3 b, Brick* res, Scratch& s) {
        Sampler sample{in, bounds};
        const IVec3 origin = brick_box(b).min;
        for (u32 i = 0; i < kBrickVolume; ++i) {
            const IVec3 q = origin + local_point(i);
            s.values[i] = box.contains(q) ? sample.at(inverse(center_of(q))) : u16{0};
        }
        res->assign(s.values.data());
    });
    return true;
}

constexpr f64 kPi = 3.14159265358979323846;

struct Rotation {
    f64 c = 1, s = 0;
    static Rotation degrees(f64 d) {
        const f64 q = d / 90.0;
        if (q == std::floor(q)) { // quarter turns move voxels exactly
            constexpr f64 kCos[] = {1, 0, -1, 0}, kSin[] = {0, 1, 0, -1};
            const i64 k = static_cast<i64>(q) & 3;
            return {kCos[k], kSin[k]};
        }
        return {std::cos(d * kPi / 180.0), std::sin(d * kPi / 180.0)};
    }
    // Right-hand rotation around `axis` through `o`.
    Vec apply(const Vec& p, i32 axis, const Vec& o, bool inverse) const {
        const i32 u = (axis + 1) % 3, v = (axis + 2) % 3;
        const f64 a = p.v[u] - o.v[u], b = p.v[v] - o.v[v], sn = inverse ? -s : s;
        Vec r = p;
        r.v[u] = o.v[u] + a * c - b * sn;
        r.v[v] = o.v[v] + a * sn + b * c;
        return r;
    }
};

template <class F> void each_corner(const IBox& b, F&& fn) {
    for (u32 k = 0; k < 8; ++k) {
        fn(Vec{{static_cast<f64>((k & 1) ? b.max.x + 1 : b.min.x),
                static_cast<f64>((k & 2) ? b.max.y + 1 : b.min.y),
                static_cast<f64>((k & 4) ? b.max.z + 1 : b.min.z)}});
    }
}

bool radial(const Volume& in, const Modifier& m, jobs::Pool* pool, Volume* out, std::string* error) {
    const i32 count = m.integer(0), axis = m.integer(1);
    const Vec o{{m.num(2, 0), m.num(2, 1), m.num(2, 2)}};
    const f64 total = m.num(3);
    const i32 steps = std::abs(total) == 360.0 ? count : std::max(1, count - 1);
    std::vector<Rotation> turns;
    CopyMap map;
    u64 entries = 0;
    const std::vector<IVec3> bricks = in.sorted_bricks();
    for (u32 i = 0; i < static_cast<u32>(count); ++i) {
        turns.push_back(Rotation::degrees(total * i / steps));
        for (const IVec3 b : bricks) {
            Extent e;
            each_corner(brick_box(b), [&](const Vec& p) { e.add(turns.back().apply(p, axis, o, false)); });
            IBox box;
            if (!e.box(&box, error) || !add_copy(map, box, i, &entries, error)) {
                return false;
            }
        }
    }
    std::vector<u64> keys;
    std::vector<const std::vector<u32>*> lists;
    split_map(map, &keys, &lists);
    const IBox bounds = in.bounds();
    run_bricks(keys, pool, out, [&](u32 index, IVec3 b, Brick* res, Scratch& s) {
        const IVec3 origin = brick_box(b).min;
        std::fill(s.values.begin(), s.values.end(), u16{0});
        for (const u32 copy : *lists[index]) {
            Sampler sample{in, bounds};
            for (u32 i = 0; i < kBrickVolume; ++i) {
                if (s.values[i] == 0) {
                    s.values[i] =
                        sample.at(turns[copy].apply(center_of(origin + local_point(i)), axis, o, true));
                }
            }
        }
        res->assign(s.values.data());
    });
    return true;
}

bool twist(const Volume& in, const Modifier& m, jobs::Pool* pool, Volume* out, std::string* error) {
    const i32 axis = m.integer(0), u = (axis + 1) % 3, v = (axis + 2) % 3;
    const IBox b = in.bounds();
    const f64 lo = comp(b.min, axis), len = comp(b.size(), axis);
    Vec o{};
    for (const i32 k : {u, v}) {
        o.v[k] = (comp(b.min, k) + comp(b.max, k) + 1) * 0.5;
    }
    // The outline of a turning rectangle stays within the circle through its corners.
    const f64 r = std::hypot(comp(b.size(), u) * 0.5, comp(b.size(), v) * 0.5);
    Extent e;
    each_corner(b, [&](Vec p) {
        for (const i32 k : {u, v}) {
            p.v[k] = o.v[k] + (p.v[k] > o.v[k] ? r : -r);
        }
        e.add(p);
    });
    IBox box;
    if (!e.box(&box, error)) {
        return false;
    }
    // One rotation per layer: from 0 in the first one to `degrees` in the last one.
    std::vector<Rotation> layers;
    for (i32 i = 0; i < static_cast<i32>(len); ++i) {
        layers.push_back(Rotation::degrees(len > 1 ? m.num(1) * i / (len - 1) : 0.0));
    }
    return resample(in, box, pool, out, error, [&](const Vec& p) {
        const i64 i = static_cast<i64>(p.v[axis] - lo);
        return layers[static_cast<usize>(std::clamp<i64>(i, 0, static_cast<i64>(layers.size()) - 1))].apply(
            p, axis, o, true);
    });
}

bool bend(const Volume& in, const Modifier& m, jobs::Pool* pool, Volume* out, std::string* error) {
    const i32 axis = m.integer(0), toward = m.integer(1) / 2;
    const f64 sign = m.integer(1) % 2 == 0 ? 1.0 : -1.0;
    if (toward == axis) {
        *error = "'toward' must not be along 'axis'";
        return false;
    }
    const f64 angle = m.num(2) * kPi / 180.0;
    const IBox b = in.bounds();
    if (angle < 1e-6) {
        copy_voxels(in, out);
        return true;
    }
    // The middle line of the part becomes an arc of the same length that starts at the low end.
    const f64 lo = comp(b.min, axis), len = comp(b.size(), axis);
    const f64 mid = (comp(b.min, toward) + comp(b.max, toward) + 1) * 0.5;
    const f64 radius = len / angle;
    const auto forward = [&](Vec p) {
        const f64 a = (p.v[axis] - lo) / radius, d = radius - (p.v[toward] - mid) * sign;
        p.v[axis] = lo + std::sin(a) * d;
        p.v[toward] = mid + sign * (radius - std::cos(a) * d);
        return p;
    };
    Extent e;
    each_corner(b, [&](Vec p) {
        const i32 steps = static_cast<i32>(len);
        for (i32 i = 0; i <= steps; ++i) {
            p.v[axis] = lo + i;
            e.add(forward(p));
        }
    });
    for (i32 k = 0; k < 3; ++k) { // the extremes of the arc may lie between the samples
        if (k == axis || k == toward) {
            e.lo[k] -= 1;
            e.hi[k] += 1;
        }
    }
    IBox box;
    if (!e.box(&box, error)) {
        return false;
    }
    return resample(in, box, pool, out, error, [&](Vec p) {
        const f64 x = p.v[axis] - lo, y = radius - (p.v[toward] - mid) * sign;
        f64 a = std::atan2(x, y);
        if (a < 0 && a + 2 * kPi <= angle) {
            a += 2 * kPi;
        }
        p.v[axis] = lo + a * radius;
        p.v[toward] = mid + sign * (radius - std::hypot(x, y));
        return p;
    });
}

bool taper(const Volume& in, const Modifier& m, jobs::Pool* pool, Volume* out, std::string* error) {
    const i32 axis = m.integer(0), u = (axis + 1) % 3, v = (axis + 2) % 3;
    const f64 scale = m.num(1);
    const IBox b = in.bounds();
    const f64 lo = comp(b.min, axis), len = comp(b.size(), axis);
    Vec o{};
    for (const i32 k : {u, v}) {
        o.v[k] = (comp(b.min, k) + comp(b.max, k) + 1) * 0.5;
    }
    Extent e;
    each_corner(b, [&](Vec p) {
        for (const i32 k : {u, v}) {
            p.v[k] = o.v[k] + (p.v[k] - o.v[k]) * std::max(1.0, scale);
        }
        e.add(p);
    });
    IBox box;
    if (!e.box(&box, error)) {
        return false;
    }
    return resample(in, box, pool, out, error, [&](Vec p) {
        const f64 t = len > 1 ? (p.v[axis] - 0.5 - lo) / (len - 1) : 0.0;
        const f64 f = 1.0 + (scale - 1.0) * t;
        for (const i32 k : {u, v}) {
            p.v[k] = f > 1e-6 ? o.v[k] + (p.v[k] - o.v[k]) / f : 1e30; // the tip of a cone: nothing
        }
        return p;
    });
}

void recolor(const Volume& in, const Modifier& m, jobs::Pool* pool, Volume* out) {
    const u16 from = static_cast<u16>(m.integer(0)), to = static_cast<u16>(m.integer(1));
    run_bricks(brick_keys(in), pool, out, [&](u32, IVec3 b, Brick* res, Scratch& s) {
        in.find_brick(b)->decode(s.values.data());
        for (u16& v : s.values) {
            v = v != 0 && (from == 0 || v == from) ? to : v;
        }
        res->assign(s.values.data());
    });
}

} // namespace

// ---- table access ----

const ModifierInfo& modifier_info(ModifierType t) {
    return kInfo[static_cast<usize>(t)];
}

bool parse_modifier_type(std::string_view s, ModifierType* out) {
    for (usize i = 0; i < std::size(kInfo); ++i) {
        if (s == kInfo[i].name) {
            *out = static_cast<ModifierType>(i);
            return true;
        }
    }
    return false;
}

std::string_view choice_name(const ParamDesc& d, i32 index) {
    std::string_view rest = d.choices ? d.choices : "";
    for (; index > 0; --index) {
        const usize bar = rest.find('|');
        rest = bar == std::string_view::npos ? std::string_view() : rest.substr(bar + 1);
    }
    return rest.substr(0, rest.find('|'));
}

i32 choice_index(const ParamDesc& d, std::string_view name) {
    for (i32 i = 0; i <= static_cast<i32>(d.hi); ++i) {
        if (!name.empty() && choice_name(d, i) == name) {
            return i;
        }
    }
    return -1;
}

Modifier make_modifier(ModifierType t) {
    Modifier m;
    m.type = t;
    const std::span<const ParamDesc> params = modifier_info(t).params;
    for (usize i = 0; i < params.size(); ++i) {
        std::copy(std::begin(params[i].def), std::end(params[i].def), m.values[i].v);
    }
    return m;
}

bool check_param(const ParamDesc& d, const ParamValue& v, std::string* error) {
    for (u32 c = 0; c < d.components(); ++c) {
        const f64 x = v.v[c];
        if (!(x >= d.lo && x <= d.hi) || (d.integral() && x != std::floor(x))) {
            *error = std::format("'{}' must be {} in {}..{}", d.name,
                                 d.integral() ? "an integer" : "a number", d.lo, d.hi);
            return false;
        }
    }
    return true;
}

u64 modifier_hash(const Modifier& m) {
    u64 h = noise::mix(m.id + (static_cast<u64>(m.type) << 32) + (m.enabled ? u64{1} << 40 : 0));
    for (const ParamValue& p : m.values) {
        for (const f64 v : p.v) {
            h = noise::mix(h ^ std::bit_cast<u64>(v == 0.0 ? 0.0 : v)); // -0.0 is 0
        }
    }
    return h;
}

u32 modifier_operand(const Modifier& m) {
    return m.type == ModifierType::Boolean ? static_cast<u32>(m.num(0)) : 0;
}

void set_modifier_operand(Modifier& m, u32 part) {
    if (m.type == ModifierType::Boolean) {
        m.values[0].v[0] = part;
    }
}

bool apply_modifier(const Volume& in, const Modifier& m, const Volume* operand, IVec3 operand_delta,
                    jobs::Pool* pool, Volume* out, std::string* error) {
    if (in.count() == 0 && m.type != ModifierType::Boolean) {
        return true;
    }
    switch (m.type) {
    case ModifierType::Mirror:
        return mirror(in, m, pool, out, error);
    case ModifierType::Array:
        return array(in, m, pool, out, error);
    case ModifierType::Radial:
        return radial(in, m, pool, out, error);
    case ModifierType::Boolean:
        return boolean(in, m, operand, operand_delta, pool, out, error);
    case ModifierType::Hollow:
        hollow(in, m, pool, out);
        return true;
    case ModifierType::Thicken: {
        const i32 a = m.integer(0);
        const IBox b = in.bounds();
        const IVec3 grow{std::max(a, 0), std::max(a, 0), std::max(a, 0)};
        if (!in_model_range({b.min - grow, b.max + grow})) {
            return range_error(error);
        }
        if (a == 0) {
            copy_voxels(in, out);
            return true;
        }
        displace(in, std::max(a, 0), std::max(-a, 0), m.integer(1), static_cast<u16>(m.integer(2)), pool, out,
                 [a](IVec3) { return a; });
        return true;
    }
    case ModifierType::Smooth: {
        Volume step;
        const Volume* from = &in;
        for (i32 i = 0; i < m.integer(1); ++i) {
            Volume next;
            smooth_once(*from, m.integer(0), pool, &next);
            step = std::move(next);
            from = &step;
        }
        *out = std::move(step);
        return true;
    }
    case ModifierType::Noise: {
        const i32 a = m.integer(0), scale = m.integer(1), dir = m.integer(3);
        const u64 seed = noise::mix(static_cast<u64>(m.integer(2)) + 0x6D6F6469ull);
        const IBox b = in.bounds();
        if (!in_model_range({b.min - IVec3{a, a, a}, b.max + IVec3{a, a, a}})) {
            return range_error(error);
        }
        // Shifted by a part of a cell: noise is 0 at cell corners, and flat faces often lie on them.
        const i32 shift = scale / 3 + 1;
        displace(in, dir == 2 ? 0 : a, dir == 1 ? 0 : a, kSphere, 0, pool, out, [=](IVec3 p) {
            // Values above 2/3 are rare: stretched so that `amount` is really reached.
            const i64 n = std::clamp<i64>(
                i64{noise::noise3(seed, p.x + shift, p.y + shift, p.z + shift, scale)} * 3 / 2, -noise::kOne,
                noise::kOne);
            const i64 v = n * a;
            const i32 d = static_cast<i32>((std::abs(v) + noise::kOne / 2) / noise::kOne);
            return dir == 2 ? -d : dir == 1 ? d : v < 0 ? -d : d;
        });
        return true;
    }
    case ModifierType::Twist:
        return twist(in, m, pool, out, error);
    case ModifierType::Bend:
        return bend(in, m, pool, out, error);
    case ModifierType::Taper:
        return taper(in, m, pool, out, error);
    case ModifierType::Recolor:
        recolor(in, m, pool, out);
        return true;
    case ModifierType::Count:
        break;
    }
    return true;
}

} // namespace vf::model
