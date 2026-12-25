#include "app/stages_doc.h"

#include "app/engine.h"
#include "platform/platform.h"

#include <format>

namespace vf {
namespace {

constexpr usize kMaxUndo = 100, kMaxFile = 16u << 20;

bool read(const std::string& path, stages::Stages* out, u64* time, std::string* error) {
    std::string text;
    return platform::file_write_time(path, time) && platform::file_read_all(path, &text, kMaxFile, error) &&
           stages::parse_stages(text, path, out, error);
}

// Opens what the stages are computed from, unless it is open.
bool open_sources(VfEngine& e, const std::string& path, const stages::Setup& s, std::string* error) {
    const std::string dir = platform::path_parent(path) + "/";
    const std::string wiki = platform::path_absolute(dir + s.wiki);
    const std::string board = s.board.empty() ? std::string() : platform::path_absolute(dir + s.board);
    return ((e.wiki.open && e.wiki.path == wiki) || open_wiki(e.wiki, wiki, error)) &&
           (board.empty() || (e.board.open && e.board.path == board) || open_board(e, board, error));
}

void changed(VfEngine& e) {
    StagesRuntime& r = e.stages;
    const bool quests = !r.stages.setup.board.empty() && e.board.open;
    r.result = stages::compute(r.stages, e.wiki.wiki, e.wiki.index, quests ? &e.board.setup : nullptr,
                               quests ? &e.board.content : nullptr);
    r.wiki_seen = e.wiki.revision;
    r.board_seen = e.board.revision;
    ++r.revision;
}

bool write(StagesRuntime& r, const stages::Stages& s, std::string* error) {
    if (!platform::file_write_atomic(r.path, stages::stages_to_toml(s), error)) {
        return false;
    }
    (void)platform::file_write_time(r.path, &r.file_time);
    r.broken.clear();
    return true;
}

void push(std::deque<stages::Stages>& to, stages::Stages s) {
    to.push_back(std::move(s));
    if (to.size() > kMaxUndo) {
        to.pop_front();
    }
}

} // namespace

bool open_stages(VfEngine& e, std::string_view path, std::string* error) {
    StagesRuntime next;
    next.path = platform::path_absolute(path);
    if (!platform::file_exists(next.path)) {
        *error = std::format("there is no file {}", next.path);
        return false;
    }
    if (!read(next.path, &next.stages, &next.file_time, error) ||
        !open_sources(e, next.path, next.stages.setup, error)) {
        return false;
    }
    next.open = true;
    next.shown = e.stages.shown;
    next.revision = e.stages.revision;
    e.stages = std::move(next);
    changed(e);
    return true;
}

bool refresh_stages(VfEngine& e, std::string* error) {
    StagesRuntime& r = e.stages;
    if (!r.open) {
        return true;
    }
    std::string ignored;
    if (!open_sources(e, r.path, r.stages.setup, error)) { // another one was opened meanwhile
        return false;
    }
    (void)refresh_wiki(e.wiki, &ignored); // their own pages tell
    if (!r.stages.setup.board.empty()) {
        (void)refresh_board(e, &ignored);
    }
    u64 time = 0;
    bool fresh = e.wiki.revision != r.wiki_seen || e.board.revision != r.board_seen;
    if (platform::file_write_time(r.path, &time) && time != r.file_time) {
        stages::Stages s;
        std::string why;
        if (!read(r.path, &s, &time, &why) || !open_sources(e, r.path, s.setup, &why)) {
            r.broken = why.empty() ? std::format("{} cannot be read", r.path) : why;
        } else {
            r.broken.clear();
            if (!(s == r.stages)) {
                push(r.undo, std::move(r.stages));
                r.redo.clear();
                r.stages = std::move(s);
                fresh = true;
            }
        }
        r.file_time = time;
    }
    if (fresh) {
        changed(e);
    }
    *error = r.broken;
    return r.broken.empty();
}

bool commit_stages(VfEngine& e, stages::Stages next, std::string* error) {
    StagesRuntime& r = e.stages;
    if (!stages::validate(next, error)) {
        return false;
    }
    if (next == r.stages) {
        return true;
    }
    if (!write(r, next, error)) {
        return false;
    }
    push(r.undo, std::move(r.stages));
    r.redo.clear();
    r.stages = std::move(next);
    changed(e);
    return true;
}

bool undo_stages(VfEngine& e, bool forward, std::string* error) {
    StagesRuntime& r = e.stages;
    std::deque<stages::Stages>& from = forward ? r.redo : r.undo;
    if (from.empty()) {
        *error = forward ? "nothing to redo" : "nothing to undo";
        return false;
    }
    if (!write(r, from.back(), error)) {
        return false;
    }
    push(forward ? r.undo : r.redo, std::move(r.stages));
    r.stages = std::move(from.back());
    from.pop_back();
    changed(e);
    return true;
}

} // namespace vf
