#pragma once

#include "core/math.h"
#include "core/types.h"

#include <array>
#include <span>
#include <string>
#include <string_view>

namespace vf::jobs {
class Pool;
}
namespace vf::voxel {
class Volume;
}

// Non-destructive modifiers of a model part (chapter 11, "Модификаторы", ADR-046): a stack applied
// in order to the source voxels. Types are described by one table (names, parameters, limits): the
// commands, the file format and the editor panel are all driven by it.
namespace vf::model {

enum class ModifierType : u8 {
    Mirror,
    Array,
    Radial,
    Boolean,
    Hollow,
    Thicken,
    Smooth,
    Noise,
    Twist,
    Bend,
    Taper,
    Recolor,
    Count
};

enum class ParamKind : u8 { Int, Number, Choice, IntVec, NumVec, Part, Color };

struct ParamDesc {
    const char* name;
    ParamKind kind;
    f64 def[3];
    f64 lo, hi;
    const char* choices; // Choice: "x|y|z"; the value is the index
    const char* doc;
    bool required = false; // must be given when the modifier is added

    u32 components() const { return kind == ParamKind::IntVec || kind == ParamKind::NumVec ? 3 : 1; }
    bool integral() const { return kind != ParamKind::Number && kind != ParamKind::NumVec; }
};

struct ModifierInfo {
    const char* name;
    const char* doc;
    std::span<const ParamDesc> params;
};
const ModifierInfo& modifier_info(ModifierType t);
bool parse_modifier_type(std::string_view s, ModifierType* out);
// Index of a choice by its name, -1 if there is none; and back.
i32 choice_index(const ParamDesc& d, std::string_view name);
std::string_view choice_name(const ParamDesc& d, i32 index);

constexpr usize kMaxModifierParams = 5;
constexpr usize kMaxModifiers = 32; // per part

// Every kind fits a double exactly: integers, part ids, palette indices and choice indices too.
struct ParamValue {
    f64 v[3] = {};
    friend bool operator==(const ParamValue&, const ParamValue&) = default;
};

struct Modifier {
    u32 id = 0; // unique within the part
    ModifierType type = ModifierType::Mirror;
    bool enabled = true;
    std::array<ParamValue, kMaxModifierParams> values; // in the order of modifier_info(type).params

    f64 num(usize i, usize c = 0) const { return values[i].v[c]; }
    i32 integer(usize i, usize c = 0) const { return static_cast<i32>(values[i].v[c]); }
    IVec3 ivec(usize i) const { return {integer(i, 0), integer(i, 1), integer(i, 2)}; }
    friend bool operator==(const Modifier&, const Modifier&) = default;
};

Modifier make_modifier(ModifierType t);                                        // default values
bool check_param(const ParamDesc& d, const ParamValue& v, std::string* error); // kind and limits
u64 modifier_hash(const Modifier& m);

// The part a boolean refers to; 0 for other types or a removed part.
u32 modifier_operand(const Modifier& m);
void set_modifier_operand(Modifier& m, u32 part);

constexpr u64 kMaxResultBricks = 32'768; // of one modifier's output (1024^3 voxels)

// Applies one modifier: `out` (empty) receives the result. `operand`: the other part of a boolean,
// a voxel p of `in` lies at p + operand_delta in it. Work is split over `pool` (nullptr: this
// thread); the result does not depend on the number of threads. Fails if the result would be too
// large or leave the coordinate range.
bool apply_modifier(const voxel::Volume& in, const Modifier& m, const voxel::Volume* operand,
                    IVec3 operand_delta, jobs::Pool* pool, voxel::Volume* out, std::string* error);

} // namespace vf::model
