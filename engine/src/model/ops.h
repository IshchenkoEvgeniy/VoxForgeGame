#pragma once

#include "core/math.h"
#include "core/types.h"
#include "model/model.h"
#include "voxel/volume.h"

#include <string>
#include <string_view>
#include <vector>

// Editing operations and text "vision" of voxel models. Headless and deterministic: one thread,
// fixed iteration order. docs/architecture/11-voxel-editor.md, "Функции".
namespace vf::model {

// add: write the colour; remove: erase; paint: recolour non-empty voxels only.
enum class EditMode : u8 { Add, Remove, Paint };
bool parse_edit_mode(std::string_view s, EditMode* out);

constexpr u16 apply_mode(EditMode m, u16 old, u16 color) {
    switch (m) {
    case EditMode::Add:
        return color;
    case EditMode::Remove:
        return 0;
    case EditMode::Paint:
        return old != 0 ? color : u16{0};
    }
    return old;
}

enum class Shape : u8 { Box, Ellipsoid, Cylinder, Cone, Pyramid, Torus };
bool parse_shape(std::string_view s, Shape* out);

struct PrimitiveDesc {
    Shape shape = Shape::Box;
    IBox box;          // the primitive is inscribed in this box (inclusive)
    i32 axis = 1;      // 0 = X, 1 = Y, 2 = Z: axis of cylinder, cone, pyramid and torus
    bool flip = false; // cone and pyramid: apex at the low end of the axis instead of the high end
    i32 hollow = 0;    // > 0: keep only a shell of this thickness
};

// Each returns the number of changed voxels.
u64 fill_box(voxel::Volume& v, const IBox& box, EditMode mode, u16 color);
// Fails (returns false, *error) for a torus whose box is too thin for its ring.
bool draw_primitive(voxel::Volume& v, const PrimitiveDesc& d, EditMode mode, u16 color, u64* changed,
                    std::string* error);
// radius 0: a 26-connected one-voxel line (3D Bresenham); radius > 0: a capsule.
u64 draw_line(voxel::Volume& v, IVec3 a, IVec3 b, f32 radius, EditMode mode, u16 color);
// Brush stroke through `points` (editor pencil / eraser / paint brush, model.brush): a sphere of
// `radius` swept along each segment (capsules), or a cube of half-size floor(radius) stamped at
// every voxel step. One point is a single stamp. Returns the number of changed voxels.
enum class BrushShape : u8 { Sphere, Cube };
u64 brush_stroke(voxel::Volume& v, const IVec3* points, usize count, f32 radius, BrushShape shape,
                 EditMode mode, u16 color);
// Replaces the 6-connected region of voxels equal to the start voxel by `color`, inside `limit`.
// plane_axis >= 0 keeps the fill in the layer of `start` along that axis (2D fill).
u64 flood_fill(voxel::Volume& v, IVec3 start, u16 color, const IBox& limit, i32 plane_axis);
// Recolours non-empty voxels in `box` (only those equal to `from`, if from != 0) to `to`.
u64 replace_color(voxel::Volume& v, const IBox& box, u16 from, u16 to);

// Composite read of `box` in model space (offsets applied): `only` part, or all visible parts with
// later parts over earlier ones. Layout of read_box: X fastest, then Z, then Y.
void read_region(const Model& m, const Part* only, const IBox& box, std::vector<u16>* out);
usize region_index(const IBox& box, IVec3 p);

// How a 2D picture of the model is laid out. dir +1: coordinate grows to the right (col), down
// (row) or away from the viewer (depth); -1 the opposite.
struct ViewAxes {
    i32 col_axis, col_dir, row_axis, row_dir, depth_axis, depth_dir;
};
// "front" (viewer at +Z), "back", "left" (viewer at -X), "right", "top" (viewer at +Y, model front
// at the bottom of the picture), "bottom".
bool parse_view(std::string_view s, ViewAxes* out);
// Orientation of slices: axis Z as the front view, X as the right view, Y as the top view.
ViewAxes slice_axes(i32 axis);
std::string describe_axes(const ViewAxes& a); // e.g. "cols x+, rows y-, depth z-"

struct Picture {
    i32 width = 0, height = 0;
    std::vector<u16> color; // width * height, row-major from the top-left
    std::vector<i32> depth; // projection only: layers from the near face of `box`, -1 = no voxel
    IBox box;               // model-space region the picture covers
};
// A slice at `layer` of the model region `box` (only the two picture axes of `box` are used).
void slice_picture(const Model& m, const Part* only, i32 axis, i32 layer, const IBox& box, Picture* out);
// Silhouette with depth: the first non-empty voxel along the view direction for each pixel.
void projection_picture(const Model& m, const Part* only, const ViewAxes& axes, const IBox& box,
                        Picture* out);

// Voxel counts per palette index (65536 entries) of one volume.
void color_counts(const voxel::Volume& v, std::vector<u64>* counts);
// 6-connected components of the non-empty voxels of `box` (largest size in *largest). Returns -1
// if the box is larger than `max_voxels` (not computed).
i64 count_components(const Model& m, const Part* only, const IBox& box, u64 max_voxels, u64* largest);

// Transform of a whole volume, baked into its voxels (Object mode R / S, ADR-036): mirror, then
// scale, then rotate around `axis` by `degrees` (right-hand rule), around the centre of the
// volume's bounds. Quarter turns and mirrors at scale 1 move voxels exactly (integer math, the
// bounds stay centred like transform_selected); any other angle or scale resamples with the
// nearest voxel (each output voxel takes the source voxel under its centre).
struct VolumeTransform {
    i32 axis = 1;
    f32 degrees = 0;
    f32 scale[3] = {1, 1, 1};
    i32 mirror_axis = -1;    // -1: none
    bool has_center = false; // about `center` (volume coordinates), otherwise the centre of the bounds
    f32 center[3] = {};
};
// True when the transform moves voxels without resampling.
bool is_exact(const VolumeTransform& t);
// Writes the result into `out` (cleared first). Fails without output if the result leaves the
// coordinate range or its box exceeds `max_bricks` bricks.
bool transform_volume(const voxel::Volume& src, const VolumeTransform& t, u64 max_bricks, voxel::Volume* out,
                      std::string* error);
} // namespace vf::model
