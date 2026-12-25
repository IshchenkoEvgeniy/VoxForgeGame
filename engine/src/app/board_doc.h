#pragma once

#include "board/board.h"

#include <deque>
#include <string>
#include <utility>
#include <vector>

struct VfEngine;

// The open board of the content (board.*, ADR-095). The files of the game are the truth: every edit is
// written at once, and what somebody else has written is read before the next edit.
namespace vf {

struct BoardRuntime {
    bool open = false;
    bool shown = false; // the page of the board covers the viewport
    std::string path;
    board::Setup setup;
    board::Content content;
    std::vector<board::Problem> problems; // of this revision
    u64 file_time = 0;
    std::vector<std::pair<std::string, u64>> times; // of the files of the content
    std::deque<std::vector<board::File>> undo, redo;
    std::string focus;    // id of a row or a group to show, taken by the page
    std::string broken;   // a file on the disk cannot be read: what is wrong
    u64 revision = 0;     // changes with everything above
    u64 wiki_seen = 0;    // revision of the encyclopedia the problems were found with
    u64 next_look_ns = 0; // the page looks at the files once a second
};

// Also opens the encyclopedia the board names.
[[nodiscard]] bool open_board(VfEngine& e, std::string_view path, std::string* error);
// Takes over files that have changed on disk. False: one of them is broken (the board stays as it was).
[[nodiscard]] bool refresh_board(VfEngine& e, std::string* error);
// Writes the files that are different as one undo step. On failure nothing changes.
[[nodiscard]] bool commit_board(VfEngine& e, board::Content next, std::string* error);
[[nodiscard]] bool undo_board(VfEngine& e, bool forward, std::string* error);

} // namespace vf
