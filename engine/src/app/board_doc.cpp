#include "app/board_doc.h"

#include "app/engine.h"
#include "platform/platform.h"

#include <algorithm>
#include <format>

namespace vf {
namespace {

constexpr usize kMaxUndo = 100, kMaxFile = 16u << 20;

std::string beside(const BoardRuntime& r, const std::string& path) {
    const bool absolute = path.starts_with('/') || path.starts_with('\\') || path.find(':') != path.npos;
    return absolute ? path : platform::path_parent(r.path) + "/" + path;
}

std::string full(const BoardRuntime& r, const board::File& f) {
    return beside(r, f.groups ? r.setup.groups : r.setup.rows) + "/" + f.name;
}

std::vector<board::File> list_files(const BoardRuntime& r) {
    std::vector<board::File> out;
    for (const bool groups : {true, false}) {
        std::vector<std::string> names =
            platform::dir_list(beside(r, groups ? r.setup.groups : r.setup.rows));
        std::sort(names.begin(), names.end());
        for (std::string& n : names) {
            if (n.ends_with(".toml")) {
                out.push_back({std::move(n), groups, {}});
            }
        }
    }
    return out;
}

std::vector<std::pair<std::string, u64>> look(const BoardRuntime& r, const std::vector<board::File>& files) {
    std::vector<std::pair<std::string, u64>> out;
    for (const board::File& f : files) {
        u64 time = 0;
        (void)platform::file_write_time(full(r, f), &time);
        out.emplace_back(full(r, f), time);
    }
    return out;
}

bool read_all(const BoardRuntime& r, std::vector<board::File> files, board::Content* out,
              std::string* error) {
    for (board::File& f : files) {
        if (!platform::file_read_all(full(r, f), &f.text, kMaxFile, error)) {
            return false;
        }
    }
    return board::read_content(std::move(files), out, error);
}

bool read_setup(const std::string& path, board::Setup* out, u64* time, std::string* error) {
    std::string text;
    return platform::file_write_time(path, time) && platform::file_read_all(path, &text, kMaxFile, error) &&
           board::parse_board(text, path, out, error);
}

void changed(VfEngine& e) {
    BoardRuntime& r = e.board;
    r.wiki_seen = e.wiki.revision;
    r.problems = board::check(r.setup, r.content, e.wiki.open ? &e.wiki.wiki : nullptr,
                              e.wiki.open ? &e.wiki.index : nullptr);
    ++r.revision;
}

const board::File* find(const std::vector<board::File>& list, const board::File& f) {
    const auto it = std::find_if(list.begin(), list.end(), [&](const board::File& o) {
        return o.name == f.name && o.groups == f.groups;
    });
    return it == list.end() ? nullptr : &*it;
}

// From the files `from` to the files `to`.
bool write_files(const BoardRuntime& r, const std::vector<board::File>& from,
                 const std::vector<board::File>& to, std::string* error) {
    for (const board::File& f : to) {
        const board::File* old = find(from, f);
        if ((!old || old->text != f.text) && !platform::file_write_atomic(full(r, f), f.text, error)) {
            return false;
        }
    }
    for (const board::File& f : from) { // an undone edit has made it
        if (!find(to, f) && !platform::file_delete(full(r, f))) {
            *error = std::format("cannot delete {}", full(r, f));
            return false;
        }
    }
    return true;
}

bool replace(VfEngine& e, board::Content next, std::string* error) {
    BoardRuntime& r = e.board;
    if (!write_files(r, r.content.files, next.files, error)) {
        std::string ignored; // back to what it was, as far as the disk lets
        (void)write_files(r, next.files, r.content.files, &ignored);
        return false;
    }
    r.content = std::move(next);
    r.times = look(r, list_files(r));
    r.broken.clear();
    changed(e);
    return true;
}

void push(std::deque<std::vector<board::File>>& to, std::vector<board::File> files) {
    to.push_back(std::move(files));
    if (to.size() > kMaxUndo) {
        to.pop_front();
    }
}

} // namespace

bool open_board(VfEngine& e, std::string_view path, std::string* error) {
    BoardRuntime next;
    next.path = platform::path_absolute(path);
    if (!platform::file_exists(next.path)) {
        *error = std::format("there is no file {}", next.path);
        return false;
    }
    if (!read_setup(next.path, &next.setup, &next.file_time, error)) {
        return false;
    }
    const std::vector<board::File> files = list_files(next);
    next.times = look(next, files);
    if (!read_all(next, files, &next.content, error)) {
        return false;
    }
    if (!next.setup.wiki.empty()) {
        const std::string wiki = platform::path_absolute(beside(next, next.setup.wiki));
        if ((!e.wiki.open || e.wiki.path != wiki) && !open_wiki(e.wiki, wiki, error)) {
            return false;
        }
    }
    next.open = true;
    next.shown = e.board.shown;
    next.revision = e.board.revision;
    e.board = std::move(next);
    changed(e);
    return true;
}

bool refresh_board(VfEngine& e, std::string* error) {
    BoardRuntime& r = e.board;
    if (!r.open) {
        return true;
    }
    std::string ignored;
    (void)refresh_wiki(e.wiki, &ignored); // its own page tells
    u64 time = 0;
    const bool setup = platform::file_write_time(r.path, &time) && time != r.file_time;
    const std::vector<board::File> files = list_files(r);
    std::vector<std::pair<std::string, u64>> times = look(r, files);
    if (setup || times != r.times) {
        board::Setup s = r.setup;
        std::string why;
        if (setup) {
            r.file_time = time;
            if (!read_setup(r.path, &s, &time, &why)) {
                r.broken = why;
                *error = why;
                return false;
            }
            if (s.rows != r.setup.rows || s.groups != r.setup.groups) { // other files: as if opened anew
                return open_board(e, std::string(r.path), error);
            }
        }
        r.times = std::move(times);
        board::Content next;
        if (!read_all(r, files, &next, &why)) {
            r.broken = why;
            *error = why;
            return false;
        }
        r.broken.clear();
        r.setup = std::move(s);
        if (next.files != r.content.files) {
            push(r.undo, std::move(r.content.files));
            r.redo.clear();
        }
        r.content = std::move(next);
        changed(e);
    } else if (e.wiki.revision != r.wiki_seen) {
        changed(e);
    }
    *error = r.broken;
    return r.broken.empty();
}

bool commit_board(VfEngine& e, board::Content next, std::string* error) {
    BoardRuntime& r = e.board;
    if (next.files == r.content.files) {
        return true;
    }
    if (!next.errors.empty()) {
        *error = next.errors.front();
        return false;
    }
    std::vector<board::File> before = r.content.files;
    if (!replace(e, std::move(next), error)) {
        return false;
    }
    push(r.undo, std::move(before));
    r.redo.clear();
    return true;
}

bool undo_board(VfEngine& e, bool forward, std::string* error) {
    BoardRuntime& r = e.board;
    std::deque<std::vector<board::File>>& from = forward ? r.redo : r.undo;
    if (from.empty()) {
        *error = forward ? "nothing to redo" : "nothing to undo";
        return false;
    }
    board::Content next;
    std::vector<board::File> before = r.content.files;
    if (!board::read_content(from.back(), &next, error) || !replace(e, std::move(next), error)) {
        return false;
    }
    push(forward ? r.undo : r.redo, std::move(before));
    from.pop_back();
    return true;
}

} // namespace vf
