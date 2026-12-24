#pragma once

#include "plan/plan.h"
#include "wiki/wiki.h"

#include <deque>
#include <string>
#include <utility>
#include <vector>

// The open encyclopedia (wiki.*, ADR-090). As with the plan, the file is the truth: every edit is written
// at once, and what somebody else has written is read before the next edit. The content files a section
// names are read again when they change.
namespace vf {

struct WikiRuntime {
    bool open = false;
    bool shown = false; // the Encyclopedia page of the editor covers the viewport
    std::string path;
    wiki::Wiki wiki;
    wiki::Data data;
    wiki::Index index; // points into the two above: built anew whenever they change
    plan::Plan plan;   // the cards that entries name
    std::string plan_path;
    u64 file_time = 0, plan_time = 0;
    std::vector<std::pair<std::string, u64>> sources; // files of the content with their time
    std::deque<wiki::Wiki> undo, redo;
    std::string focus;       // "section/id" or "section" to show, taken by the page
    std::string focus_text;  // to look for on the page
    bool focus_edit = false; // the entry or section as a form
    std::string broken;      // the file on disk cannot be read: what is wrong
    u64 revision = 0;        // changes with everything above
    u64 next_look_ns = 0;    // the page looks at the files once a second
};

[[nodiscard]] bool open_wiki(WikiRuntime& r, std::string_view path, std::string* error);
// Takes over files that have changed on disk. False: the encyclopedia is broken (it stays as it was).
[[nodiscard]] bool refresh_wiki(WikiRuntime& r, std::string* error);
// Checks, writes and takes over an edited encyclopedia as one undo step. On failure nothing changes.
[[nodiscard]] bool commit_wiki(WikiRuntime& r, wiki::Wiki next, std::string* error);
[[nodiscard]] bool undo_wiki(WikiRuntime& r, bool forward, std::string* error);
// wiki::check and the cards the plan does not have.
std::vector<wiki::Problem> wiki_problems(const WikiRuntime& r);
// A path written in the encyclopedia, relative to it.
std::string wiki_file(const WikiRuntime& r, std::string_view path);

} // namespace vf
