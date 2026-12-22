#pragma once

#include "plan/plan.h"

#include <deque>
#include <string>

struct VfEngine;

// The open project plan (plan.*, ADR-055). The file is the truth: every edit is written at once, and what
// somebody else has written (an agent with a text editor, git) is read before the next edit.
namespace vf {

struct PlanRuntime {
    bool open = false;
    bool shown = false; // the Plan page of the editor covers the viewport
    std::string path;
    plan::Plan plan;
    u64 file_time = 0;
    std::deque<plan::Plan> undo, redo;
    std::string focus;    // a card to show, taken by the page
    std::string broken;   // the file on disk cannot be read: what is wrong
    u64 revision = 0;     // changes with the plan
    u64 next_look_ns = 0; // the page looks at the file once a second
};

[[nodiscard]] bool open_plan(PlanRuntime& r, std::string_view path, std::string* error);
// Takes over a file that has changed on disk. False: it is broken (the plan stays as it was).
[[nodiscard]] bool refresh_plan(PlanRuntime& r, std::string* error);
// Checks, writes and takes over an edited plan as one undo step. On failure nothing changes.
[[nodiscard]] bool commit_plan(PlanRuntime& r, plan::Plan next, std::string* error);
[[nodiscard]] bool undo_plan(PlanRuntime& r, bool forward, std::string* error);

} // namespace vf
