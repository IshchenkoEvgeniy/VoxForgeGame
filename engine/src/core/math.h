#pragma once

#include "core/types.h"

#include <algorithm>

// Integer vector math for voxel addressing (docs/architecture/04-voxel-world.md, "Координаты").
namespace vf {

struct IVec3 {
    i32 x = 0, y = 0, z = 0;

    friend constexpr bool operator==(IVec3 a, IVec3 b) = default;
    friend constexpr IVec3 operator+(IVec3 a, IVec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
    friend constexpr IVec3 operator-(IVec3 a, IVec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
};

constexpr IVec3 min3(IVec3 a, IVec3 b) {
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)};
}
constexpr IVec3 max3(IVec3 a, IVec3 b) {
    return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)};
}

// Axis-aligned box of voxels with INCLUSIVE bounds: {min, max} = {[0,0,0], [1,1,1]} is 8 voxels.
// A box with max < min on any axis is empty (`IBox::none()`).
struct IBox {
    IVec3 min{0, 0, 0};
    IVec3 max{-1, -1, -1};

    static constexpr IBox none() { return {}; }
    static constexpr IBox point(IVec3 p) { return {p, p}; }

    constexpr bool empty() const { return max.x < min.x || max.y < min.y || max.z < min.z; }
    constexpr IVec3 size() const {
        return empty() ? IVec3{0, 0, 0} : IVec3{max.x - min.x + 1, max.y - min.y + 1, max.z - min.z + 1};
    }
    constexpr i64 volume() const {
        const IVec3 s = size();
        return static_cast<i64>(s.x) * s.y * s.z;
    }
    constexpr bool contains(IVec3 p) const {
        return p.x >= min.x && p.x <= max.x && p.y >= min.y && p.y <= max.y && p.z >= min.z && p.z <= max.z;
    }
    constexpr IBox intersect(const IBox& o) const { return {max3(min, o.min), min3(max, o.max)}; }
    constexpr void extend(IVec3 p) {
        if (empty()) {
            min = max = p;
        } else {
            min = min3(min, p);
            max = max3(max, p);
        }
    }
    constexpr void extend(const IBox& o) {
        if (!o.empty()) {
            extend(o.min);
            extend(o.max);
        }
    }
    friend constexpr bool operator==(const IBox& a, const IBox& b) = default;
};

} // namespace vf
