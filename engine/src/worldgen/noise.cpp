#include "worldgen/noise.h"

#include <algorithm>

namespace vf::worldgen {
namespace {

struct Cell {
    i32 index;
    i32 frac; // 16.16, [0, 1)
    i32 fade; // 6t^5 - 15t^4 + 10t^3
};

Cell cell_of(i32 v, i32 scale) {
    Cell c{};
    c.index = floor_div(v, scale);
    c.frac = static_cast<i32>((static_cast<i64>(v) - static_cast<i64>(c.index) * scale) * kOne / scale);
    const i64 t = c.frac;
    const i64 t3 = (t * t >> 16) * t >> 16;
    c.fade = static_cast<i32>(t3 * ((t * (6 * t - 15 * kOne) >> 16) + 10 * kOne) >> 16);
    return c;
}

i32 lerp(i32 a, i32 b, i32 t) {
    return a + static_cast<i32>(static_cast<i64>(b - a) * t >> 16);
}

i32 dot2(u64 h, i32 x, i32 z) { // four diagonals and four axes
    switch (h >> 61) {
    case 0:
        return x + z;
    case 1:
        return x - z;
    case 2:
        return z - x;
    case 3:
        return -x - z;
    case 4:
        return x + x / 2;
    case 5:
        return -x - x / 2;
    case 6:
        return z + z / 2;
    default:
        return -z - z / 2;
    }
}

i32 dot3(u64 h, i32 x, i32 y, i32 z) { // the edges of a cube (Perlin 2002)
    const u32 g = static_cast<u32>(h >> 60);
    const i32 u = g < 8 ? x : y;
    const i32 v = g < 4 ? y : (g == 12 || g == 14) ? x : z;
    return ((g & 1) ? -u : u) + ((g & 2) ? -v : v);
}

} // namespace

i32 noise2(u64 seed, i32 x, i32 z, i32 scale) {
    const Cell cx = cell_of(x, scale), cz = cell_of(z, scale);
    const auto corner = [&](i32 dx, i32 dz) {
        return dot2(hash3(seed, cx.index + dx, 0, cz.index + dz), cx.frac - dx * kOne, cz.frac - dz * kOne);
    };
    const i32 v =
        lerp(lerp(corner(0, 0), corner(1, 0), cx.fade), lerp(corner(0, 1), corner(1, 1), cx.fade), cz.fade);
    return std::clamp(v, -kOne, kOne);
}

i32 noise3(u64 seed, i32 x, i32 y, i32 z, i32 scale) {
    const Cell cx = cell_of(x, scale), cy = cell_of(y, scale), cz = cell_of(z, scale);
    const auto corner = [&](i32 dx, i32 dy, i32 dz) {
        return dot3(hash3(seed, cx.index + dx, cy.index + dy, cz.index + dz), cx.frac - dx * kOne,
                    cy.frac - dy * kOne, cz.frac - dz * kOne);
    };
    const auto plane = [&](i32 dy) {
        return lerp(lerp(corner(0, dy, 0), corner(1, dy, 0), cx.fade),
                    lerp(corner(0, dy, 1), corner(1, dy, 1), cx.fade), cz.fade);
    };
    return std::clamp(lerp(plane(0), plane(1), cy.fade), -kOne, kOne);
}

i32 fractal2(u64 seed, i32 x, i32 z, i32 scale, u32 octaves) {
    i64 sum = 0, weight = 0;
    for (u32 o = 0; o < octaves && scale >= 2; ++o, scale /= 2) {
        const i64 w = kOne >> o;
        sum += noise2(mix(seed + o), x, z, scale) * w;
        weight += w;
    }
    return static_cast<i32>(sum / std::max<i64>(weight, 1));
}

} // namespace vf::worldgen
