#pragma once

#include "core/types.h"

// Integer gradient noise (ADR-040, ADR-043), used by terrain generation and model modifiers: no floating
// point, so the same seed gives the same terrain with any compiler, optimisation level and CPU.
namespace vf::noise {

constexpr i32 kOne = 1 << 16; // fixed point 16.16

constexpr u64 mix(u64 h) { // SplitMix64 finaliser
    h = (h ^ (h >> 30)) * 0xBF58476D1CE4E5B9ull;
    h = (h ^ (h >> 27)) * 0x94D049BB133111EBull;
    return h ^ (h >> 31);
}
constexpr u64 hash3(u64 seed, i32 x, i32 y, i32 z) {
    u64 h = mix(seed + 0x9E3779B97F4A7C15ull * (static_cast<u32>(x) + 1ull));
    h = mix(h + 0x9E3779B97F4A7C15ull * (static_cast<u32>(y) + 1ull));
    return mix(h + 0x9E3779B97F4A7C15ull * (static_cast<u32>(z) + 1ull));
}

constexpr i32 floor_div(i32 a, i32 b) {
    return a / b - (a % b < 0 ? 1 : 0);
}

// Smooth noise with cells of `scale` voxels (>= 2), clamped to [-kOne, kOne]; 0 at cell corners.
i32 noise2(u64 seed, i32 x, i32 z, i32 scale);
i32 noise3(u64 seed, i32 x, i32 y, i32 z, i32 scale);
// `octaves` layers, each with half the scale and half the weight of the previous one.
i32 fractal2(u64 seed, i32 x, i32 z, i32 scale, u32 octaves);

} // namespace vf::noise
