#pragma once

#include "core/types.h"

#include <string>
#include <string_view>
#include <vector>

// What the launcher window offers (ADR-060, docs/architecture/11-voxel-editor.md, "Лаунчер"): buttons
// that start programs of a project — the game, the editor, its plan, tests. One text file,
// *.vflaunch.toml, in the repository of the project. The engine knows nothing about what is in it.
namespace vf::launcher {

constexpr std::string_view kLauncherExt = ".vflaunch.toml";
constexpr usize kMaxItems = 200;

struct Group {
    std::string id, title;
};

struct Item {
    std::string id; // a-z, 0-9, '-', '_', '.'
    std::string title, doc, group;
    std::vector<std::string> command; // program and arguments; no shell
    std::string cwd;                  // relative to the folder of the file
    std::string open;                 // instead of a command: a file or folder for the system to show
    bool window = false;              // opens a window: it is asked to close, not ended
    std::string alone;                // items with the same word do not run at the same time
};

struct Board {
    std::string title;
    std::vector<Group> groups;
    std::vector<Item> items;

    const Item* find(std::string_view id) const;
};

[[nodiscard]] bool parse_board(std::string_view text, std::string_view path, Board* out, std::string* error);

// Output of a program as lines for people: valid UTF-8, no colour codes, what "\r" overwrote is gone.
// At most `max` last lines; `text` may begin in the middle of a line (`cut`).
std::vector<std::string> log_lines(std::string_view text, usize max, bool cut);

} // namespace vf::launcher
