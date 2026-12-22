#pragma once

#include "core/math.h"
#include "core/types.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

// Shape templates (*.vfshape.toml; docs/architecture/11-voxel-editor.md, "Семейства блоков и
// тестовый стенд", ADR-038, ADR-051): the geometry of a block without its material. Boxes on the
// 1/16 grid (written with parameters, or drawn as a model), state properties, symmetries and
// neighbour rules. A family (family.h) fills it with a material.
//
// Axes: X east, Y up, Z south. A shape is drawn facing north (-Z), in its lower half.
namespace vf::blocks {

constexpr i32 kCell = 16;                 // voxels per block side
constexpr u32 kCellVoxels = 16 * 16 * 16; // of one block
constexpr u32 kMaxBlockStates = 1024;     // per block type
constexpr u32 kMaxShapeElements = 256;    // after `repeat` and drawn parts
constexpr u32 kShapeFormatVersion = 1;

// Directions: horizontal ones clockwise from above, so a quarter turn is +1.
enum Dir : u8 { North, East, South, West, Up, Down };
constexpr IVec3 kDirVec[6] = {{0, 0, -1}, {1, 0, 0}, {0, 0, 1}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
constexpr const char* kDirName[6] = {"north", "east", "south", "west", "up", "down"};
constexpr u8 opposite(u8 d) {
    return d < 4 ? static_cast<u8>((d + 2) & 3) : static_cast<u8>(d ^ 1);
}
constexpr u8 turned(u8 d, u32 quarters) {
    return d < 4 ? static_cast<u8>((d + quarters) & 3) : d;
}

struct Property {
    std::string name;
    std::vector<std::string> values;
    u32 default_index = 0;
    friend bool operator==(const Property&, const Property&) = default;
};

// `when = { facing = "north", half = ["top", "bottom"] }`: every property has one of the values.
struct Condition {
    std::string property;
    std::vector<std::string> values;
};

// An integer, or "=expr" over the parameters, numeric properties and `i` of repeat.
struct Coord {
    i32 value = 0;
    std::string expr; // without '='; empty: `value`
};

struct Element {
    std::string name;
    std::string slot = "main";
    Coord from[3], to[3]; // voxels, `to` exclusive
    Coord repeat{1, {}};
    std::vector<Condition> when;
    bool each_side = false; // drawn for north; repeated for the other sides, `north` in `when` turns too
    u32 line = 0;
};

// Neighbour rules: a closed set of engine mechanisms, chosen and tuned by data (rules.h).
struct Rule {
    enum class Kind : u8 { ConnectSides, StairCorner, InLine, Pair, Orient } kind = Kind::ConnectSides;
    std::vector<std::string> tags; // connect_sides, in_line: neighbours with one of these tags
    bool full_face = false;        // connect_sides: also to a full face turned to us
    std::string property;          // in_line: the property it sets; pair: the half
    std::string facing;            // orient: look | look_opposite | face
    std::string half, axis;        // orient: "hit" | "face"
    friend bool operator==(const Rule&, const Rule&) = default;
};
const char* rule_name(Rule::Kind k);
std::string rules_json(std::span<const Rule> rules); // [{"type": ..., ...}], as family.put takes them

struct Param {
    std::string name;
    i32 value = 0;
};

struct Shape {
    std::string name, description;
    std::string path; // empty: built into the engine
    std::vector<Param> params;
    std::vector<Property> properties; // sorted by name, like world::VoxelType
    std::string rotate;               // property north/east/south/west: turns the drawing
    std::string axis;                 // property x/y/z: lays the drawing (drawn along y) down
    std::string flip, flip_value;     // property and its value that mirrors the drawing vertically
    std::string tall;                 // property of two values: lower and upper block of a 32-high drawing
    std::string interact;             // boolean property that a use toggles (open, powered)
    bool material_rotates = false;    // the pattern turns with the drawing (logs), or stays in place
    i32 collision_height = 0;         // 0: like the geometry
    bool climbable = false;           // bodies climb it: ladders, vines
    std::vector<std::string> tags;    // what neighbours connect to
    u8 tag_sides = 0x0F;              // drawn sides (bit per Dir) that offer the tags
    std::vector<Rule> rules;
    std::vector<Element> elements;
};

// Parses a template; a drawn one (`model = "x.vfmodel.toml"`, relative to `path`) loads its model:
// parts are elements by name, palette names are slots. Errors: "file:line: what to fix".
[[nodiscard]] bool parse_shape(std::string_view text, std::string_view path, Shape* out, std::string* error);
[[nodiscard]] bool load_shape(std::string_view path, Shape* out, std::string* error);
// The templates that come with the engine (assets/editor/presets/shapes), by name.
[[nodiscard]] bool preset_shapes(std::vector<Shape>* out, std::string* error);

// A box of one state in its final orientation, inside the block (0..16, `to` exclusive).
struct Box {
    IVec3 from, to;
    u32 element = 0; // index in Shape::elements
    friend bool operator==(const Box&, const Box&) = default;
};

// How a state turns the drawing.
struct Orientation {
    u8 quarters = 0; // clockwise around Y, after the flip
    u8 axis = 1;     // 0 X, 1 Y, 2 Z
    bool flip = false;
    bool upper = false;         // the upper block of a tall drawing
    IVec3 apply(IVec3 p) const; // a voxel of the drawing -> the block
};

// Mixed-radix states, the last property changes fastest (the numbering of world::VoxelRegistry).
u32 state_count(std::span<const Property> props);
u32 state_value(std::span<const Property> props, u32 state, u32 prop);
u32 with_value(std::span<const Property> props, u32 state, u32 prop, u32 value);
u32 default_state(std::span<const Property> props);
i32 find_property(std::span<const Property> props, std::string_view name); // -1: none
// "facing=north,half=top"; empty without properties.
std::string state_text(std::span<const Property> props, u32 state);

// Boxes of a state, in drawing order (a later box covers an earlier one).
[[nodiscard]] bool state_boxes(const Shape& s, std::span<const Param> params, u32 state,
                               std::vector<Box>* boxes, Orientation* turn, std::string* error);

} // namespace vf::blocks
