#include "app/plan_doc.h"

#include "platform/platform.h"

#include <format>

namespace vf {
namespace {

constexpr usize kMaxUndo = 100, kMaxFile = 16u << 20;

bool read(const std::string& path, plan::Plan* out, u64* time, std::string* error) {
    std::string text;
    return platform::file_write_time(path, time) && platform::file_read_all(path, &text, kMaxFile, error) &&
           plan::parse_plan(text, path, out, error);
}

bool write(PlanRuntime& r, const plan::Plan& p, std::string* error) {
    if (!platform::file_write_atomic(r.path, plan::plan_to_toml(p), error)) {
        return false;
    }
    (void)platform::file_write_time(r.path, &r.file_time);
    r.broken.clear();
    ++r.revision;
    return true;
}

void push(std::deque<plan::Plan>& to, plan::Plan p) {
    to.push_back(std::move(p));
    if (to.size() > kMaxUndo) {
        to.pop_front();
    }
}

} // namespace

bool open_plan(PlanRuntime& r, std::string_view path, std::string* error) {
    PlanRuntime next;
    next.path = platform::path_absolute(path);
    if (!platform::file_exists(next.path)) {
        *error = std::format("there is no file {} (plan.new makes one)", next.path);
        return false;
    }
    if (!read(next.path, &next.plan, &next.file_time, error)) {
        return false;
    }
    next.open = true;
    next.shown = r.shown;
    next.revision = r.revision + 1;
    r = std::move(next);
    return true;
}

bool refresh_plan(PlanRuntime& r, std::string* error) {
    u64 time = 0;
    if (!r.open || !platform::file_write_time(r.path, &time)) {
        return true; // deleted or on its way: the next edit writes it again
    }
    if (time == r.file_time) {
        *error = r.broken;
        return r.broken.empty();
    }
    plan::Plan p;
    std::string why;
    if (!read(r.path, &p, &time, &why)) {
        r.broken = why.empty() ? std::format("{} cannot be read", r.path) : why;
        r.file_time = time;
        *error = r.broken;
        return false;
    }
    r.file_time = time;
    r.broken.clear();
    if (!(p == r.plan)) {
        push(r.undo, std::move(r.plan));
        r.redo.clear();
        r.plan = std::move(p);
        ++r.revision;
    }
    return true;
}

bool commit_plan(PlanRuntime& r, plan::Plan next, std::string* error) {
    if (!plan::validate(next, error)) {
        return false;
    }
    if (next == r.plan) {
        return true;
    }
    if (!write(r, next, error)) {
        return false;
    }
    push(r.undo, std::move(r.plan));
    r.redo.clear();
    r.plan = std::move(next);
    return true;
}

bool undo_plan(PlanRuntime& r, bool forward, std::string* error) {
    std::deque<plan::Plan>& from = forward ? r.redo : r.undo;
    if (from.empty()) {
        *error = forward ? "nothing to redo" : "nothing to undo";
        return false;
    }
    if (!write(r, from.back(), error)) {
        return false;
    }
    push(forward ? r.undo : r.redo, std::move(r.plan));
    r.plan = std::move(from.back());
    from.pop_back();
    return true;
}

} // namespace vf
