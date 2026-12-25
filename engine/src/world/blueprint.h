#pragma once

#include "core/math.h"
#include "core/types.h"
#include "world/voxel_content.h"
#include "world/voxel_registry.h"

#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// A piece of the world as a text file: <pack>/blueprints/<name>.toml, or saved by a player
// (docs/architecture/06-world-systems.md, "Чертежи"; ADR-093).
namespace vf::world {

// Sides by quarters clockwise, seen from above: a turn adds one.
enum class Side : u8 { North, East, South, West, Up, Down }; // -Z +X +Z -X +Y -Y
constexpr const char* kSideNames[] = {"north", "east", "south", "west", "up", "down"};
constexpr Side turned(Side s, u32 turns) {
    return s <= Side::West ? static_cast<Side>((static_cast<u32>(s) + turns) & 3) : s;
}
constexpr Side opposite(Side s) {
    return s <= Side::West ? turned(s, 2) : s == Side::Up ? Side::Down : Side::Up;
}
constexpr IVec3 step_of(Side s) {
    constexpr IVec3 k[] = {{0, 0, -1}, {1, 0, 0}, {0, 0, 1}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
    return k[static_cast<u32>(s)];
}

// What a state is after a quarter turn: values and names of properties that are sides of the compass
// ("north", "ne", "une") go round, axis = x|z swaps. Types whose values do not go round stay as they are.
class StateTurns {
  public:
    StateTurns() = default;
    explicit StateTurns(const VoxelRegistry& registry);
    VoxelState turn(VoxelState s, u32 turns) const { return (turns & 3) == 0 ? s : m_to[(turns & 3) - 1][s]; }
    bool solid(VoxelState s) const { return m_solid[s] != 0; }
    // Of a cell of a blueprint: false for air, for "keep" and for what one walks through.
    bool solid_or_none(u32 cell) const { return cell < m_solid.size() && m_solid[cell] != 0; }

  private:
    std::vector<VoxelState> m_to[3];
    std::vector<u8> m_solid;
};

struct Blueprint {
    static constexpr i32 kMaxSide = 128;
    static constexpr u32 kKeep = 0xFFFFFFFF; // the world stays as it is

    std::string name; // "pack:tower"
    IVec3 size{0, 0, 0};
    i32 ground = 0;         // the layer that stands on the ground: those below are cellars
    std::vector<u32> cells; // states or kKeep; X fastest, then Z, then Y
    struct Marker {         // the engine does not know what for
        std::string name;
        IVec3 pos;
        Side facing = Side::North;
    };
    std::vector<Marker> markers;
    struct Joint { // where another room goes on: an opening in the wall, closed until one does
        std::string kind;
        IVec3 pos; // the middle of its lowest row, on the face
        Side facing = Side::North;
        i32 wide = 1, high = 1; // of a floor or a ceiling: along X and Z
        IBox opening() const;
    };
    std::vector<Joint> joints;

    u32 at(IVec3 p) const { return cells[index(p)]; }
    usize index(IVec3 p) const {
        return static_cast<usize>(p.x) +
               static_cast<usize>(size.x) *
                   (static_cast<usize>(p.z) + static_cast<usize>(size.z) * static_cast<usize>(p.y));
    }
    IVec3 turned_size(u32 turns) const { return (turns & 1) != 0 ? IVec3{size.z, size.y, size.x} : size; }
    // Where a voxel lands after so many quarter turns, and the way back.
    IVec3 turned_pos(IVec3 p, u32 turns) const;
    IVec3 source_pos(IVec3 p, u32 turns) const;
};

using BlueprintSet = std::map<std::string, std::shared_ptr<const Blueprint>, std::less<>>;

// `path` only for messages. Collects every error.
[[nodiscard]] bool parse_blueprint(std::string_view text, std::string_view path, std::string_view name,
                                   const VoxelRegistry& registry, Blueprint* out,
                                   std::vector<std::string>* errors);
std::string blueprint_text(const Blueprint& b, const VoxelRegistry& registry);
// <pack>/blueprints/*.toml of all packs.
[[nodiscard]] bool load_blueprints(std::span<const ContentPack> packs, const VoxelRegistry& registry,
                                   BlueprintSet* out, std::vector<std::string>* errors);

} // namespace vf::world
