#pragma once

#include "blocks/shape.h"
#include "model/image.h"
#include "model/rig.h"

#include <memory>
#include <span>
#include <string>
#include <vector>

// Block models of boxes with textures (docs/architecture/08-persistence-content.md, "Модели блоков";
// ADR-010, ADR-052): what does not fit the voxel grid of families, such as plants, thin or turned
// parts. Files are the runtime format of chapter 08, models/*.toml; textures are PNG next to them.
//
// Units: 1/16 of a block for boxes and for UV, whatever the size of the texture in pixels.
// Axes as in shape.h: X east, Y up, Z south, the block is 0..16.
namespace vf::blocks {

constexpr u32 kMaxBoxElements = 512, kMaxBoxTextures = 64;
constexpr i32 kMaxTextureSide = 256;
constexpr f32 kBoxMin = -16, kBoxMax = 48; // a drawing may leave its block a little; doors are 32 high

struct BoxFace {
    bool on = true;
    std::string texture = "main"; // slot: a name in BoxModel::textures
    bool has_uv = false;          // without: by position, so the pattern goes on from box to box
    f32 uv[4] = {0, 0, 16, 16};   // left, top, right, bottom; left > right mirrors
    i32 rotation = 0;             // the picture turned clockwise: 0, 90, 180, 270
    bool cull = false;            // hidden by an opaque neighbour on this side
    friend bool operator==(const BoxFace&, const BoxFace&) = default;
};

struct BoxElement {
    std::string name = "box";
    model::Vec3 from{0, 0, 0}, to{16, 16, 16};
    model::Vec3 angles{}, origin{8, 8, 8}; // degrees about X, then Y, then Z, around `origin`
    BoxFace faces[6];                      // by Dir
    std::vector<Condition> when;
    f32 wind = 0; // 0..1: sways in the wind
    // The shape for bodies and rays: with such a box in a state its other boxes only show. It needs no faces.
    bool solid = false;
};

struct BoxTexture {
    std::string slot;
    std::string path;                          // absolute; empty: never saved
    std::shared_ptr<const model::Image> image; // null: the file is missing, or a slot a family fills
    bool dirty = false;
};

struct BoxModel {
    std::string name = "untitled";
    i32 texture_size[2] = {16, 16}; // of new textures, pixels
    bool material_rotates = false;
    i32 collision_height = 0;
    // A property with sides of the world: the boxes are drawn for "north", the rest are turns of them.
    std::string turns;
    std::vector<BoxTexture> textures;
    std::vector<BoxElement> elements;

    const BoxTexture* texture(std::string_view slot) const;
    BoxTexture* texture(std::string_view slot);
};

// "element 3 'post': what is wrong"; true if the model can be shown and saved.
[[nodiscard]] bool validate(const BoxModel& m, std::string* error);

// `path` names the file in errors; textures are found relative to it, or by name in `images`.
// A missing picture is a warning.
[[nodiscard]] bool parse_box_model(std::string_view text, std::string_view path, BoxModel* out,
                                   std::vector<std::string>* warnings, std::string* error,
                                   const model::ImageFiles* images = nullptr);
std::string box_model_to_toml(const BoxModel& m, std::string_view path);
// Blockbench projects (.bbmodel) and Java block models (.json). What has no counterpart is a warning.
[[nodiscard]] bool import_blockbench(std::string_view json, std::string_view path, BoxModel* out,
                                     std::vector<std::string>* warnings, std::string* error);

// ---- geometry ----

// The place of a face in the block before the element turns: seen from outside, the picture starts
// at `corner` and goes along `right` and `down` (whole sides).
struct FaceFrame {
    model::Vec3 corner, right, down;
};
FaceFrame face_frame(const BoxElement& e, u8 face);
void auto_uv(const BoxElement& e, u8 face, f32 (&uv)[4]);
void face_uv(const BoxElement& e, u8 face, f32 (&uv)[4]); // its own, or the automatic one
model::Affine element_matrix(const BoxElement& e);

// A face as a grid of cells, one per texel it shows. `cells`: texel index (y * width + x), row by row
// from the picture's top left as seen on the face; -1 outside of the picture.
struct FaceGrid {
    i32 width = 0, height = 0;
    std::vector<i32> cells;
};
FaceGrid face_grid(const BoxElement& e, u8 face, i32 texture_width, i32 texture_height);
bool shown_in(const BoxElement& e, std::span<const std::pair<std::string, std::string>> state);
// The element of a model with `turns` for the block that faces `side`.
BoxElement turned_to(const BoxElement& e, std::string_view side);

// ---- pixels ----

enum class PixelTool : u8 { Pencil, Line, Rect, Fill, Replace };
bool parse_pixel_tool(std::string_view s, PixelTool* out);
struct Pixel {
    i32 x = 0, y = 0;
};
// Pencil: every point; line: through the points; rect: filled, between two points; fill: from each
// point; replace: the colour under each point, everywhere. Returns the number of changed pixels.
u32 paint(model::Image& img, PixelTool tool, std::span<const Pixel> points, u32 rgba);
model::Image make_texture(i32 width, i32 height, u32 rgba);

std::string relative_path(std::string_view from_dir, std::string_view path); // with '/', ".." if needed

} // namespace vf::blocks
