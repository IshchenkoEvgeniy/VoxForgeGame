#pragma once

#include "core/types.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

// Voxel types and states (docs/architecture/04-voxel-world.md, "Состояния вокселей и реестр").
// A state is a type plus property values, "core:log[axis=y]". Every combination has a numeric id
// (u16, ADR-040); ids depend only on the set of types, never on load order, and are never saved:
// files store state names.
namespace vf::world {

using VoxelState = u16;
constexpr VoxelState kAir = 0; // "core:air", always present
constexpr u32 kMaxVoxelStates = 1u << 16;

// Per-state flags (flat table, one lookup in hot loops).
constexpr u8 kVoxelSolid = 1u << 0;    // collides, can be stood on
constexpr u8 kVoxelOpaque = 1u << 1;   // blocks light and sight
constexpr u8 kVoxelFullCube = 1u << 2; // fills the whole cell
constexpr u8 kVoxelFluid = 1u << 3;
constexpr u8 kVoxelClimbable = 1u << 4;
constexpr u8 kVoxelOccludes = 1u << 5; // derived: opaque full cube, hides neighbour faces

struct VoxelProperty {
    std::string name;
    std::vector<std::string> values;
    u32 default_index = 0;
};

// How a type is drawn (docs/architecture/05-rendering.md). Pictures are files of the content packs;
// the simulation never reads any of this.
struct VoxelLook {
    // By face: +X -X +Y -Y +Z -Z (mesh::Face). Several pictures are variants, one is chosen per voxel.
    // Empty: the flat colour.
    std::vector<std::string> textures[6];
    bool rotates = false; // the picture may be turned by quarters, chosen per voxel
    std::string axis;     // property x|y|z that lays the block down: a log along its axis
    bool has_color = false;
    u8 color[3] = {0, 0, 0}; // sRGB; without one it comes from the name
};

// How a type behaves next to others: neighbour rules as written in the pack. blocks/world_blocks.h
// checks and runs them (the closed set of blocks/rules.h).
struct VoxelRule {
    std::string type; // connect_sides, stair_corner, in_line, pair, orient
    std::vector<std::string> tags;
    bool full_face = false;
    std::string property, facing, half, axis;
};
struct VoxelBehavior {
    std::vector<std::string> tags;
    u8 tag_sides = 0x0F; // north, east, south, west
    std::string tall;    // property of the two halves of a pair
    // Property of two values that a use switches (world.use): an open door. A climbable type can be
    // climbed only in the second one: a hatch over a ladder.
    std::string interact;
    std::vector<VoxelRule> rules;
};

// A fluid that spreads (sim/fluids.h). Its states are the values of the property "level": source, 1..reach
// (how strong it still is), falling.
struct VoxelFlow {
    u32 reach = 0;       // blocks aside from a source on level ground; 0: does not flow
    u32 every = 5;       // ticks per block
    bool renews = false; // between two sources a new one appears
};

// A block that changes by itself (sim/life.h): one entry of `changes` as written in the pack. Exactly one
// of the actions; names of types and tags in the lists.
struct VoxelChangeRule {
    std::string where;               // file and line, for errors
    f32 every = 60;                  // seconds, on average
    std::string next;                // the next value of this property
    std::string to;                  // another state; the action when no other is given: air
    std::string structure;           // grows into one of <pack>/structures
    std::vector<std::string> spread; // turns one of these next to it into itself
    std::string ignite;              // sets this state beside something flammable
    bool burn = false;               // is a fire: goes over to what is flammable, dies without it
    // Conditions.
    std::vector<std::pair<std::string, std::string>> when; // property = value
    std::vector<std::string> on;                           // directly below
    std::vector<std::string> near, far;                    // there is one within reach, there is none
    std::vector<std::string> without; // no way to one of these over blocks with this rule (leaves, a log)
    i32 within = 4;                   // blocks aside for near and far, steps for without
    i32 light = -1, dark = -1;        // at least, at most, 0..15, of sky and lamps; -1: any
    i32 rain = -1;                    // rain or snow comes down on it: 0 no, 1 yes, -1 any
    i32 covered = -1;                 // the block above lets no light through: 0 no, 1 yes, -1 any
};

struct VoxelType {
    std::string name;                      // "core:granite"
    std::vector<VoxelProperty> properties; // sorted by name (build does it)
    u8 flags = kVoxelSolid | kVoxelOpaque | kVoxelFullCube;
    f32 hardness = 1.0f;
    u8 light[3] = {0, 0, 0}; // emission, 0..15 per channel
    u8 light_filter = 15;    // light lost when passing through, 0..15
    char ascii = '#';        // symbol of view.ascii_slice
    VoxelLook look;
    VoxelBehavior behavior;
    VoxelFlow flow;
    std::vector<VoxelChangeRule> changes;
    u8 flammable = 0; // percent: how easily fire takes it
    // The content has no such type any more: a plain cube that keeps the name for the voxels that are there
    // (docs/architecture/08-persistence-content.md, "Перезагрузка"; ADR-091). Nobody can place it.
    bool lost = false;
    // Assigned by VoxelRegistry::build.
    VoxelState first_state = 0;
    u32 state_count = 1;
    VoxelState default_state = 0;
};

// Lowercase identifier of packs, types, properties and values: [a-z0-9_]+.
bool is_voxel_identifier(std::string_view s);

class VoxelRegistry {
  public:
    VoxelRegistry(); // only core:air

    // Replaces the content. Types are sorted by name, so equal sets give equal ids. core:air is
    // added by the registry and must not be in `types`. On error the registry is unchanged.
    [[nodiscard]] bool build(std::vector<VoxelType> types, std::string* error) {
        return rebuild(std::move(types), nullptr, nullptr, error);
    }
    struct Moved {
        VoxelState from, to;
    };
    // The same, but the states of `before` keep their numbers and new ones follow behind; types that are
    // not among `types` stay as lost ones. A type with other properties than before cannot keep its
    // numbers: `moved` says what each of its old states is now, sorted by `from`.
    [[nodiscard]] bool rebuild(std::vector<VoxelType> types, const VoxelRegistry* before,
                               std::vector<Moved>* moved, std::string* error);

    // "core:log[axis=y]"; omitted properties take their defaults, "core:log" is the default state.
    [[nodiscard]] bool find_state(std::string_view name, VoxelState* out, std::string* error) const;
    // Canonical full name with every property; empty for an unknown id.
    std::string state_name(u32 state) const;
    const VoxelType* find_type(std::string_view name) const;
    // For voxels that are there already (saves): also states of lost types. Properties and values that the
    // type does not have are passed over; `exact` says whether there were any. False: no such type.
    [[nodiscard]] bool find_saved_state(std::string_view name, VoxelState* out, bool* exact) const;
    // A number that stands for a state. Types that got other properties leave unused ones behind.
    bool is_state(u32 state) const {
        return state == kAir || (state < state_count() && m_type_of[state] != 0);
    }

    const std::vector<VoxelType>& types() const { return m_types; } // air first, then by name
    u32 state_count() const { return static_cast<u32>(m_flags.size()); }

    // Hot path: `state` must be a valid id.
    u8 flags(VoxelState state) const { return m_flags[state]; }
    u8 light_filter(VoxelState state) const { return m_light_filter[state]; }
    const VoxelType& type_of(VoxelState state) const { return m_types[m_type_of[state]]; }

  private:
    VoxelRegistry(std::vector<VoxelType> types, u32 states); // numbered types
    const VoxelType* find_any_type(std::string_view name) const;
    std::vector<VoxelType> m_types;
    std::vector<u16> m_type_of; // state -> index in m_types
    std::vector<u8> m_flags;
    std::vector<u8> m_light_filter;
};

// Types for voxels whose names (state_name) the registry does not know, with the properties and values that
// the names have; together with those of lost types that it has already. For VoxelRegistry::rebuild.
std::vector<VoxelType> lost_types(const VoxelRegistry& registry, std::span<const std::string> states);

// How high the fluid stands in its cell, 0..1; `covered`: the same fluid lies above it.
f32 fluid_height(const VoxelRegistry& registry, u32 state, bool covered);

} // namespace vf::world
