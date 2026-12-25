#pragma once

#include "core/types.h"

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vf::wiki {
struct Wiki;
struct Index;
struct Row;
} // namespace vf::wiki
namespace vf::board {
struct Setup;
struct Content;
} // namespace vf::board

// The way of the player through the game as stages: wood, stone, copper (ADR-096,
// docs/architecture/11-voxel-editor.md, "Этапы игры"). People name the stages, what each begins with and what
// should appear on it; where everything else belongs is computed from the recipes, the tools and the quests.
namespace vf::stages {

constexpr std::string_view kStagesExt = ".vfstages.toml";
constexpr usize kMaxStages = 64, kMaxList = 500;
constexpr u32 kNever = 0xffffffff;

// Rows of a section of the encyclopedia that give things. The names are keys of the content.
struct Way {
    std::string section;
    std::string gives;       // ids of things; if a row has none, the things whose `Setup::places` is the row
    std::string amount;      // a row with 0 here gives nothing
    std::string needs;       // all of these
    std::string any;         // any thing that has one of these values in `Setup::tags`
    std::string at;          // a place that has to be made first: a workbench
    std::string tool, level; // a thing with this tool and at least this level; level 0: also by hand
    std::vector<std::string> groups; // only rows in these groups of the section: what lies in the world
    friend bool operator==(const Way&, const Way&) = default;
};
struct Setup {
    std::string wiki, board;               // relative to the file; the board may be missing
    std::string things;                    // section: items
    std::string tool, level, tags, places; // keys of things
    std::string enemies;                   // section, may be empty
    std::string enemy_gives = "drops";     // field of enemies
    std::vector<Way> ways;
    friend bool operator==(const Setup&, const Setup&) = default;
};

struct Stage {
    std::string id, title, goal;
    std::vector<std::string> start;   // things it begins with: whatever needs them comes no earlier
    std::vector<std::string> things;  // should be got here for the first time
    std::vector<std::string> enemies; // are met here for the first time
    friend bool operator==(const Stage&, const Stage&) = default;
};
struct Stages {
    std::string title;
    Setup setup;
    std::vector<Stage> list; // in the order of the game
    const Stage* find(std::string_view id) const;
    friend bool operator==(const Stages&, const Stages&) = default;
};
[[nodiscard]] bool parse_stages(std::string_view text, std::string_view path, Stages* out,
                                std::string* error);
std::string stages_to_toml(const Stages& s); // stable
[[nodiscard]] bool validate(const Stages& s, std::string* error);

struct Thing {
    u32 stage = kNever;   // the first it belongs to
    u32 natural = kNever; // the first it could be got on; of what a stage begins with it may be earlier
    std::string how;      // the row that gives it, "recipes/torch"
    std::vector<std::string> needs; // things (and "quest <id>") that way asks for
};
struct Problem {
    u32 stage = kNever; // kNever: of none
    bool hole = false;  // nothing is wrong, something is missing
    std::string what;   // English with {} for `about`, then for `where`
    std::string about, where;
    std::string entry; // of the encyclopedia, or "quest/id"
    std::string text() const;
};
struct Result {
    std::map<std::string, Thing, std::less<>> things; // every one in the content
    std::map<std::string, u32, std::less<>> quests;
    std::vector<Problem> problems;
};
// `bs`, `bc`: the board, may be null.
Result compute(const Stages& s, const wiki::Wiki& w, const wiki::Index& x, const board::Setup* bs,
               const board::Content* bc);

} // namespace vf::stages
