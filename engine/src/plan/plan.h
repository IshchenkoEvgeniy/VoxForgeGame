#pragma once

#include "core/types.h"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The plan of a project: a map of cards with a status, tasks and arrows "this first" (ADR-055,
// docs/architecture/11-voxel-editor.md, "План проекта"). One text file, *.vfplan.toml, kept in the
// repository of the project; people edit it on the Plan page of the editor, agents with plan.*.
namespace vf::plan {

constexpr std::string_view kPlanExt = ".vfplan.toml";
constexpr usize kMaxCards = 2000, kMaxTasks = 200, kMaxTitle = 200, kMaxNotes = 20000;
// A card on the map and the step of the automatic layout, in units of the map (y grows downwards).
constexpr f32 kCardW = 190, kCardH = 56, kStepX = 230, kStepY = 110;

enum class Status : u8 { Idea, Planned, Ready, Doing, Done };
constexpr usize kStatusCount = 5;
const char* status_name(Status s); // idea, planned, ready, doing, done
bool parse_status(std::string_view s, Status* out);

struct Task {
    std::string text;
    bool done = false;
    friend bool operator==(const Task&, const Task&) = default;
};

struct Card {
    std::string id; // a-z, 0-9, '-', '_', '.': stays when the title changes
    std::string title;
    Status status = Status::Planned;
    bool foundation = false;        // much stands on it: drawn with a dashed border
    std::string group;              // id of a Group; empty: none
    f32 x = 0, y = 0;               // top left corner
    std::vector<std::string> after; // ids of the cards that come first
    std::vector<Task> tasks;
    std::string notes;
    friend bool operator==(const Card&, const Card&) = default;
};

struct Group { // a frame around its cards
    std::string id, title;
    friend bool operator==(const Group&, const Group&) = default;
};

struct Plan {
    std::string title;
    std::vector<Group> groups;
    std::vector<Card> cards;

    const Card* find(std::string_view id) const;
    Card* find(std::string_view id) { return const_cast<Card*>(std::as_const(*this).find(id)); }
    const Group* find_group(std::string_view id) const;
    friend bool operator==(const Plan&, const Plan&) = default;
};

bool valid_id(std::string_view id);
// Ids are valid and unique, references exist, no card waits for itself, sizes are bounded.
[[nodiscard]] bool validate(const Plan& p, std::string* error);
[[nodiscard]] bool parse_plan(std::string_view text, std::string_view path, Plan* out, std::string* error);
std::string plan_to_toml(const Plan& p); // stable: the same plan gives the same text

// Cards that must be done before `c` and are not.
std::vector<const Card*> blockers(const Plan& p, const Card& c);
// Places all cards: what comes first is lower; groups are blocks side by side and above each other.
void layout(Plan* p);
// A free place above what the card comes after, or right of everything.
void place_new(const Plan& p, Card* c);

} // namespace vf::plan
