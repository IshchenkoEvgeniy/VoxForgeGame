#pragma once

#include "core/types.h"
#include "model/image.h"
#include "model/model.h"
#include "model/ops.h"

#include <string>
#include <vector>

// Generators and procedural colouring (phase 3 E3.2; docs/architecture/11-voxel-editor.md,
// "Процедурное моделирование"): bodies of revolution, tubes, pictures, gradients, colour noise.
// Coordinates are voxel edges: a profile height of 0 is the bottom face of the voxel `at`.
namespace vf::model {

struct Point3 {
    f32 x = 0, y = 0, z = 0;
};

// Passes through every point: straight segments or a Catmull-Rom curve, sampled at most every
// `step` voxels. `r` holds a radius per point (interpolated the same way, never negative).
struct CurvePoint {
    Point3 p;
    f32 r = 0;
};
void sample_curve(const std::vector<CurvePoint>& points, bool smooth, bool closed, f32 step,
                  std::vector<CurvePoint>* out);

struct LatheDesc {
    std::vector<CurvePoint> profile; // p.x = radius, p.y = height along the axis
    bool smooth = false;             // curve through the profile points instead of straight lines
    bool closed = false; // the profile is a closed outline (a ring, a wall), not filled to the axis
    bool even = false;   // axis at the corner of `at` (even widths) instead of its centre (odd)
    i32 axis = 1;
    IVec3 at{};
};
IBox lathe_box(const LatheDesc& d);
u64 lathe(voxel::Volume& v, const LatheDesc& d, EditMode mode, u16 color);

// A round tube through voxel centres; the radius may change from point to point.
u64 tube(voxel::Volume& v, const std::vector<CurvePoint>& samples, EditMode mode, u16 color);
u64 tube_work(const std::vector<CurvePoint>& samples); // voxels it visits

// A picture as voxels. `as`: flat - a slab `depth` thick; height - every pixel becomes a column as
// high as it is bright (1..depth); layers - the picture is a column of `layers` equal frames, the
// first one is the top layer. Pixels with alpha below 128 are empty.
enum class ImageAs : u8 { Flat, Height, Layers };
struct ImageDesc {
    ImageAs as = ImageAs::Flat;
    i32 axis = 2;  // the picture faces the positive end of this axis, like an ascii_slice of it
    i32 depth = 1; // flat: thickness; height: the highest column
    i32 layers = 1;
    IVec3 at{}; // min corner of the result
};
IBox image_box(const Image& img, const ImageDesc& d);
// `colors`: a palette index per pixel (quantize_to_palette), 0 = empty.
u64 image_voxels(voxel::Volume& v, const Image& img, const std::vector<u16>& colors, const ImageDesc& d,
                 EditMode mode);

// ---- colouring of non-empty voxels ----

struct PaintFilter {
    IBox box;
    u16 only = 0;                        // != 0: only voxels of this colour
    const voxel::Volume* mask = nullptr; // != null: only voxels selected in it
};

struct GradientDesc {
    std::vector<u16> table; // colours from start to end, at least one
    bool radial = false;    // distance from `from`, reaching the end at the distance to `to`
    Point3 from, to;        // voxel centres
    f32 dither = 0;         // 0: clean bands, 1: fully mixed neighbours
    u64 seed = 0;
};
u64 gradient(voxel::Volume& v, const GradientDesc& d, const PaintFilter& f);

struct ColorNoiseDesc {
    // One row of colours per source colour: rows[c] is used for voxels of colour c; an empty row
    // falls back to rows[0], and an empty rows[0] keeps the voxel.
    std::vector<std::vector<u16>> rows;
    i32 scale = 1;     // size of the spots in voxels; 1: every voxel by itself
    f32 amount = 1.0f; // share of voxels that change
    u64 seed = 0;
};
u64 color_noise(voxel::Volume& v, const ColorNoiseDesc& d, const PaintFilter& f);

// `steps` colours blended through `stops` (palette indices) in equal parts; new colours are added
// to the palette with the material of the nearer stop. False if the palette is full.
bool blend_colors(Model& m, const std::vector<u16>& stops, u32 steps, std::vector<u16>* out);
// `count` (odd keeps the colour itself in the middle) shades of a colour, darker to lighter by up to
// `variation` (0..1).
bool color_shades(Model& m, u16 color, f32 variation, u32 count, std::vector<u16>* out);

} // namespace vf::model
