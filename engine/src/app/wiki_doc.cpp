#include "app/wiki_doc.h"

#include "platform/platform.h"

#include <format>

namespace vf {
namespace {

constexpr usize kMaxUndo = 100, kMaxFile = 16u << 20;

bool read(const std::string& path, wiki::Wiki* out, u64* time, std::string* error) {
    std::string text;
    return platform::file_write_time(path, time) && platform::file_read_all(path, &text, kMaxFile, error) &&
           wiki::parse_wiki(text, path, out, error);
}

// The files a section names, "<folder>/<start>*<end>".
std::vector<std::string> expand(const WikiRuntime& r, const std::string& pattern) {
    const usize slash = pattern.find_last_of("/\\");
    const std::string dir = slash == std::string::npos ? std::string(".") : pattern.substr(0, slash);
    const std::string name = pattern.substr(slash == std::string::npos ? 0 : slash + 1);
    const usize star = name.find('*');
    if (star == std::string::npos) {
        return {pattern};
    }
    const std::string start = name.substr(0, star), end = name.substr(star + 1);
    std::vector<std::string> out;
    for (const std::string& n : platform::dir_list(wiki_file(r, dir))) {
        if (n.size() >= start.size() + end.size() && n.starts_with(start) && n.ends_with(end)) {
            out.push_back(dir + "/" + n);
        }
    }
    return out;
}

// True if the content or the plan is not what was read last.
bool read_content(WikiRuntime& r) {
    std::vector<std::pair<std::string, u64>> now;
    for (const wiki::Section& s : r.wiki.sections) {
        for (const std::vector<std::string>* list : {&s.source, &s.more}) {
            for (const std::string& pattern : *list) {
                for (std::string& file : expand(r, pattern)) {
                    u64 time = 0;
                    (void)platform::file_write_time(wiki_file(r, file), &time);
                    now.emplace_back(s.id + (list == &s.more ? "+" : "=") + file, time);
                }
            }
        }
    }
    bool changed = now != r.sources;
    if (changed) {
        r.sources = std::move(now);
        r.data = {};
        for (const wiki::Section& s : r.wiki.sections) {
            for (const std::vector<std::string>* list : {&s.source, &s.more}) {
                for (const std::string& pattern : *list) {
                    for (const std::string& file : expand(r, pattern)) {
                        std::string text, error;
                        if (platform::file_read_all(wiki_file(r, file), &text, kMaxFile, &error)) {
                            wiki::read_data(s, text, file, list == &s.more, &r.data);
                        } else {
                            r.data.errors.push_back(error);
                        }
                    }
                }
            }
        }
    }
    const std::string plan_path = r.wiki.plan.empty() ? std::string() : wiki_file(r, r.wiki.plan);
    u64 time = 0;
    (void)(!plan_path.empty() && platform::file_write_time(plan_path, &time));
    if (time != r.plan_time || plan_path != r.plan_path) {
        r.plan_time = time;
        r.plan_path = plan_path;
        std::string text, ignored; // a plan that is being written keeps the cards read before
        plan::Plan p;
        if (time == 0) {
            r.plan = {};
        } else if (platform::file_read_all(plan_path, &text, kMaxFile, &ignored) &&
                   plan::parse_plan(text, plan_path, &p, &ignored)) {
            r.plan = std::move(p);
        }
        changed = true;
    }
    return changed;
}

void rebuild(WikiRuntime& r) {
    r.index = wiki::build_index(r.wiki, r.data);
    ++r.revision;
}

void take(WikiRuntime& r, wiki::Wiki w) {
    const bool same_sources = w.sections == r.wiki.sections;
    r.wiki = std::move(w);
    if (!same_sources) {
        r.sources = {{"", 0}}; // read it all again
    }
    (void)read_content(r);
    rebuild(r);
}

bool write(WikiRuntime& r, const wiki::Wiki& w, std::string* error) {
    if (!platform::file_write_atomic(r.path, wiki::wiki_to_toml(w), error)) {
        return false;
    }
    (void)platform::file_write_time(r.path, &r.file_time);
    r.broken.clear();
    return true;
}

void push(std::deque<wiki::Wiki>& to, wiki::Wiki w) {
    to.push_back(std::move(w));
    if (to.size() > kMaxUndo) {
        to.pop_front();
    }
}

} // namespace

std::vector<wiki::Problem> wiki_problems(const WikiRuntime& r) {
    std::vector<wiki::Problem> list = wiki::check(r.wiki, r.data, r.index);
    for (const wiki::Row& row : r.index.rows) {
        for (usize i = 0; row.entry && i < row.entry->cards.size(); ++i) {
            if (!r.plan.find(row.entry->cards[i])) {
                list.push_back({row.key(), std::format("the plan has no card '{}'", row.entry->cards[i])});
            }
        }
    }
    return list;
}

std::string wiki_file(const WikiRuntime& r, std::string_view path) {
    const bool absolute = path.starts_with('/') || path.starts_with('\\') || path.find(':') != path.npos;
    return absolute ? std::string(path) : platform::path_parent(r.path) + "/" + std::string(path);
}

bool open_wiki(WikiRuntime& r, std::string_view path, std::string* error) {
    WikiRuntime next;
    next.path = platform::path_absolute(path);
    if (!platform::file_exists(next.path)) {
        *error = std::format("there is no file {} (wiki.new makes one)", next.path);
        return false;
    }
    wiki::Wiki w;
    if (!read(next.path, &w, &next.file_time, error)) {
        return false;
    }
    next.open = true;
    next.shown = r.shown;
    next.revision = r.revision + 1;
    r = std::move(next);
    take(r, std::move(w));
    return true;
}

bool refresh_wiki(WikiRuntime& r, std::string* error) {
    if (!r.open) {
        return true;
    }
    u64 time = 0;
    if (platform::file_write_time(r.path, &time) && time != r.file_time) { // deleted: the next edit writes it
        wiki::Wiki w;
        std::string why;
        if (!read(r.path, &w, &time, &why)) {
            r.broken = why.empty() ? std::format("{} cannot be read", r.path) : why;
        } else {
            r.broken.clear();
            if (!(w == r.wiki)) {
                push(r.undo, r.wiki);
                r.redo.clear();
                take(r, std::move(w));
            }
        }
        r.file_time = time;
    }
    if (read_content(r)) {
        rebuild(r);
    }
    *error = r.broken;
    return r.broken.empty();
}

bool commit_wiki(WikiRuntime& r, wiki::Wiki next, std::string* error) {
    if (!wiki::validate(next, error)) {
        return false;
    }
    if (next == r.wiki) {
        return true;
    }
    if (!write(r, next, error)) {
        return false;
    }
    push(r.undo, r.wiki);
    r.redo.clear();
    take(r, std::move(next));
    return true;
}

bool undo_wiki(WikiRuntime& r, bool forward, std::string* error) {
    std::deque<wiki::Wiki>& from = forward ? r.redo : r.undo;
    if (from.empty()) {
        *error = forward ? "nothing to redo" : "nothing to undo";
        return false;
    }
    if (!write(r, from.back(), error)) {
        return false;
    }
    push(forward ? r.undo : r.redo, r.wiki);
    wiki::Wiki w = std::move(from.back());
    from.pop_back();
    take(r, std::move(w));
    return true;
}

} // namespace vf
