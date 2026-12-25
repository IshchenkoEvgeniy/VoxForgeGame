#pragma once

#include "stages/stages.h"

#include <deque>
#include <string>

struct VfEngine;

// The open stages of the game (stages.*, ADR-096). As with the plan, the file is the truth. What is on each
// stage is computed anew whenever the encyclopedia, the content or the quests change.
namespace vf {

struct StagesRuntime {
    bool open = false;
    bool shown = false; // the page of the stages covers the viewport
    std::string path;
    stages::Stages stages;
    stages::Result result;
    u64 file_time = 0;
    std::deque<stages::Stages> undo, redo;
    std::string focus;  // id of a stage to show, taken by the page
    std::string broken; // the file on the disk cannot be read: what is wrong
    u64 revision = 0;
    u64 wiki_seen = 0, board_seen = 0; // revisions the result is of
    u64 next_look_ns = 0;
};

// Also opens the encyclopedia and the board the file names.
[[nodiscard]] bool open_stages(VfEngine& e, std::string_view path, std::string* error);
// Takes over what has changed on disk. False: the file is broken (the stages stay as they were).
[[nodiscard]] bool refresh_stages(VfEngine& e, std::string* error);
[[nodiscard]] bool commit_stages(VfEngine& e, stages::Stages next, std::string* error); // one undo step
[[nodiscard]] bool undo_stages(VfEngine& e, bool forward, std::string* error);

} // namespace vf
