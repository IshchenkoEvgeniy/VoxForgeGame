#pragma once

#include "blocks/family.h"

// Neighbour rules (docs/architecture/11-voxel-editor.md, "Правила соседей"): pure functions of a
// block and its six neighbours, shared by the stand and, later, the world's edit pipeline. No
// allocations without `trace`.
namespace vf::blocks {

struct Cell {
    const BlockType* type = nullptr; // null: air
    u32 state = 0;
    friend bool operator==(const Cell&, const Cell&) = default;
};

enum class Outcome : u8 { Same, Changed, Remove }; // Remove: the other half of the block is gone

// The state `self` takes next to `near` (by Dir). `trace`: which rules fired and why.
Outcome apply_rules(const Cell& self, const Cell (&near)[6], u32* state,
                    std::vector<std::string>* trace = nullptr);

// How a block is being placed.
struct Placement {
    u8 look = North; // horizontal direction the person looks in
    u8 face = Up;    // side of the block that was clicked (Up: placed on top of it)
    f32 hit_y = 0;   // height of the click inside the block, 0..1
};
// Applies the `orient` rules. Properties named in `fixed` keep the values they have.
void orient(const BlockType& t, const Placement& p, std::span<const std::string> fixed, u32* state);

} // namespace vf::blocks
