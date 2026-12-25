#pragma once

#include <string>
#include <vector>

// A game folder for players (`cargo xtask package`; docs/architecture/02-tech-stack.md, "Сборка для
// игроков"; ADR-092): start.toml next to the program says what a developer would write as arguments.
namespace vf {

struct Packaged {
    bool on = false;
    std::string title;
    std::string log_dir; // of this player: the folder of the game may be read-only
};

// Without the file nothing changes. With it the folder of the program becomes the working folder, and what
// the file says stands before `argv`.
[[nodiscard]] bool read_start_file(const std::string& dir, std::vector<std::string>* argv, Packaged* out,
                                   std::string* error);

} // namespace vf
