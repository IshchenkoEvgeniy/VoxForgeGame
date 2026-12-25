// The project plan: plan.* (ADR-055). docs/architecture/11-voxel-editor.md, "План проекта".
#include "app/engine.h"
#include "app/plan_doc.h"
#include "command/commands.h"
#include "command/params.h"
#include "platform/platform.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

using namespace plan;
using params::check_keys;

bool get_open(VfEngine& e, std::string* error) {
    if (!e.plan.open) {
        *error = "no plan is open: call plan.open or plan.new first";
        return false;
    }
    if (!refresh_plan(e.plan, error)) {
        *error = std::format("the file of the plan was changed and is broken, correct it first: {}", *error);
        return false;
    }
    return true;
}

// An array of strings; false with an error for anything else. Absent: `*has` = false.
bool get_strings(yyjson_val* p, const char* key, bool* has, std::vector<std::string>* out,
                 std::string* error) {
    yyjson_val* v = params::get(p, key);
    *has = v != nullptr;
    out->clear();
    bool ok = !v || yyjson_is_arr(v);
    usize i, n;
    yyjson_val* x;
    if (ok && v) {
        yyjson_arr_foreach(v, i, n, x) {
            ok = ok && yyjson_is_str(x);
            out->emplace_back(ok ? std::string(yyjson_get_str(x), yyjson_get_len(x)) : std::string());
        }
    }
    if (!ok) {
        *error = std::format("'{}' must be an array of strings", key);
    }
    return ok;
}

void write_strings(JsonWriter& out, const std::vector<std::string>& list) {
    out.begin_array();
    for (const std::string& s : list) {
        out.string(s);
    }
    out.end_array();
}

void write_card(const Plan& p, const Card& c, bool full, JsonWriter& out) {
    out.begin_object();
    out.key("id");
    out.string(c.id);
    out.key("title");
    out.string(c.title);
    out.key("status");
    out.string(status_name(c.status));
    if (!c.group.empty()) {
        out.key("group");
        out.string(c.group);
    }
    if (c.foundation) {
        out.key("foundation");
        out.boolean(true);
    }
    const auto done = std::count_if(c.tasks.begin(), c.tasks.end(), [](const Task& t) { return t.done; });
    if (!full) {
        if (!c.tasks.empty()) {
            out.key("tasks");
            out.string(std::format("{}/{}", done, c.tasks.size()));
        }
    } else {
        out.key("tasks");
        out.begin_array();
        for (const Task& t : c.tasks) {
            out.begin_object();
            out.key("text");
            out.string(t.text);
            out.key("done");
            out.boolean(t.done);
            out.end_object();
        }
        out.end_array();
        out.key("notes");
        out.string(c.notes);
        out.key("pos");
        out.begin_array();
        out.f64(static_cast<f64>(c.x));
        out.f64(static_cast<f64>(c.y));
        out.end_array();
        out.key("after");
        write_strings(out, c.after);
        out.key("opens");
        out.begin_array();
        for (const Card& o : p.cards) {
            if (std::find(o.after.begin(), o.after.end(), c.id) != o.after.end()) {
                out.string(o.id);
            }
        }
        out.end_array();
    }
    if (c.status != Status::Done) {
        if (const std::vector<const Card*> wait = blockers(p, c); !wait.empty()) {
            out.key("waits_for");
            out.begin_array();
            for (const Card* w : wait) {
                out.string(w->id);
            }
            out.end_array();
        }
    }
    out.end_object();
}

void write_summary(const PlanRuntime& r, JsonWriter& out) {
    out.key("path");
    out.string(r.path);
    out.key("title");
    out.string(r.plan.title);
    out.key("count");
    out.u64(r.plan.cards.size());
    u64 n[kStatusCount] = {}, tasks = 0, done = 0;
    for (const Card& c : r.plan.cards) {
        ++n[static_cast<usize>(c.status)];
        for (const Task& t : c.tasks) {
            ++tasks;
            done += t.done;
        }
    }
    for (usize i = 0; i < kStatusCount; ++i) {
        out.key(status_name(static_cast<Status>(i)));
        out.u64(n[i]);
    }
    out.key("tasks_done");
    out.u64(done);
    out.key("tasks_total");
    out.u64(tasks);
}

VfResult done(VfEngine& e, JsonWriter& out, const std::vector<std::string>* created = nullptr) {
    out.begin_object();
    write_summary(e.plan, out);
    if (created) {
        out.key("created");
        write_strings(out, *created);
    }
    out.end_object();
    return VF_OK;
}

VfResult plan_new(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view path, title;
    if (!check_keys(p, {"path", "title"}, error) || !params::get_str(p, "path", &path, error, true) ||
        !params::get_str(p, "title", &title, error, false))
        return VF_ERR_INVALID_ARG;
    std::string file(path);
    if (!file.ends_with(kPlanExt)) {
        *error = std::format("'path' must end with {}", kPlanExt);
        return VF_ERR_INVALID_ARG;
    }
    if (platform::file_exists(file)) {
        *error = std::format("{} exists: use plan.open", file);
        return VF_ERR_ALREADY_EXISTS;
    }
    Plan plan;
    plan.title = title;
    if (!platform::file_write_atomic(file, plan_to_toml(plan), error))
        return VF_ERR_UNKNOWN;
    return open_plan(e.plan, file, error) ? done(e, out) : VF_ERR_VALIDATION;
}

VfResult plan_open(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view path;
    if (!check_keys(p, {"path"}, error) || !params::get_str(p, "path", &path, error, true))
        return VF_ERR_INVALID_ARG;
    return open_plan(e.plan, path, error) ? done(e, out) : VF_ERR_VALIDATION;
}

VfResult plan_info(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view status, group;
    Status only = Status::Idea;
    if (!check_keys(p, {"status", "group"}, error) || !params::get_str(p, "status", &status, error, false) ||
        !params::get_str(p, "group", &group, error, false))
        return VF_ERR_INVALID_ARG;
    if (!status.empty() && !parse_status(status, &only)) {
        *error = "'status' is idea, planned, ready, doing or done";
        return VF_ERR_INVALID_ARG;
    }
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    const Plan& plan = e.plan.plan;
    out.begin_object();
    write_summary(e.plan, out);
    out.key("groups");
    out.begin_array();
    for (const Group& g : plan.groups) {
        out.begin_object();
        out.key("id");
        out.string(g.id);
        out.key("title");
        out.string(g.title);
        out.end_object();
    }
    out.end_array();
    out.key("cards");
    out.begin_array();
    for (const Card& c : plan.cards) {
        if ((status.empty() || c.status == only) && (group.empty() || c.group == group)) {
            write_card(plan, c, false, out);
        }
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult plan_get(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    bool has = false;
    std::vector<std::string> ids;
    if (!check_keys(p, {"cards"}, error) || !get_strings(p, "cards", &has, &ids, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    for (const std::string& id : ids) {
        if (!e.plan.plan.find(id)) {
            *error = std::format("there is no card '{}' (plan.info lists them)", id);
            return VF_ERR_NOT_FOUND;
        }
    }
    out.begin_object();
    out.key("cards");
    out.begin_array();
    for (const std::string& id : ids) {
        write_card(e.plan.plan, *e.plan.plan.find(id), true, out);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

// What can be worked on now: nothing before it is left.
VfResult plan_next(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    out.begin_object();
    out.key("cards");
    out.begin_array();
    for (const Status s : {Status::Doing, Status::Ready, Status::Planned}) {
        for (const Card& c : e.plan.plan.cards) {
            if (c.status == s && blockers(e.plan.plan, c).empty()) {
                write_card(e.plan.plan, c, true, out);
            }
        }
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

// The task an edit names: its text, or its number from 1.
Task* find_task(Card& c, const std::string& name, std::string* error) {
    for (Task& t : c.tasks) {
        if (t.text == name) {
            return &t;
        }
    }
    usize n = 0;
    for (const char ch : name) {
        n = ch >= '0' && ch <= '9' && n < 100000 ? n * 10 + static_cast<usize>(ch - '0') : 1000000;
    }
    if (n >= 1 && n <= c.tasks.size()) {
        return &c.tasks[n - 1];
    }
    *error = std::format("card '{}' has no task '{}' (give its exact text or its number)", c.id, name);
    return nullptr;
}

bool edit_card(Plan& plan, yyjson_val* v, std::vector<std::string>* created, std::string* error) {
    std::string_view id, title, status, group, notes;
    if (!yyjson_is_obj(v)) {
        *error = "'cards' must be an array of objects";
        return false;
    }
    if (!check_keys(v,
                    {"id", "title", "status", "group", "foundation", "pos", "notes", "after", "add_after",
                     "remove_after", "tasks", "add_tasks", "remove_tasks", "done", "undone"},
                    error) ||
        !params::get_str(v, "id", &id, error, false) || !params::get_str(v, "title", &title, error, false) ||
        !params::get_str(v, "status", &status, error, false) ||
        !params::get_str(v, "group", &group, error, false) ||
        !params::get_str(v, "notes", &notes, error, false))
        return false;
    std::string name(id);
    for (u32 n = 1; name.empty(); ++n) {
        const std::string free = std::format("card-{}", n);
        name = plan.find(free) ? std::string() : free;
    }
    const bool fresh = plan.find(name) == nullptr;
    if (fresh) {
        if (title.empty()) {
            *error = std::format("there is no card '{}'; a new one needs a title", name);
            return false;
        }
        plan.cards.emplace_back().id = name;
        created->push_back(name);
    }
    Card& c = *plan.find(name);
    if (params::get(v, "title")) {
        c.title = title;
    }
    if (params::get(v, "group")) {
        c.group = group;
    }
    if (params::get(v, "notes")) {
        c.notes = notes;
    }
    if (!status.empty() && !parse_status(status, &c.status)) {
        *error = "'status' is idea, planned, ready, doing or done";
        return false;
    }
    if (!params::get_bool(v, "foundation", c.foundation, &c.foundation, error)) {
        return false;
    }
    bool has = false;
    std::vector<std::string> list;
    if (!get_strings(v, "after", &has, &list, error)) {
        return false;
    }
    if (has) {
        c.after.clear();
    }
    const auto add_after = [&] {
        for (const std::string& a : list) {
            if (std::find(c.after.begin(), c.after.end(), a) == c.after.end()) {
                c.after.push_back(a);
            }
        }
    };
    add_after();
    if (!get_strings(v, "add_after", &has, &list, error)) {
        return false;
    }
    add_after();
    if (!get_strings(v, "remove_after", &has, &list, error)) {
        return false;
    }
    for (const std::string& a : list) {
        std::erase(c.after, a);
    }
    if (!get_strings(v, "tasks", &has, &list, error)) {
        return false;
    }
    if (has) { // what was ticked stays ticked
        std::vector<Task> old = std::move(c.tasks);
        c.tasks.clear();
        for (const std::string& t : list) {
            const auto it = std::find_if(old.begin(), old.end(), [&](const Task& o) { return o.text == t; });
            c.tasks.push_back({t, it != old.end() && it->done});
        }
    }
    if (!get_strings(v, "add_tasks", &has, &list, error)) {
        return false;
    }
    for (const std::string& t : list) {
        if (std::none_of(c.tasks.begin(), c.tasks.end(), [&](const Task& o) { return o.text == t; })) {
            c.tasks.push_back({t, false});
        }
    }
    for (const char* key : {"done", "undone"}) {
        if (!get_strings(v, key, &has, &list, error)) {
            return false;
        }
        for (const std::string& t : list) {
            Task* task = find_task(c, t, error);
            if (!task) {
                return false;
            }
            task->done = key[0] == 'd';
        }
    }
    if (!get_strings(v, "remove_tasks", &has, &list, error)) {
        return false;
    }
    std::vector<std::string> gone; // numbers mean the list as it was
    for (const std::string& t : list) {
        const Task* task = find_task(c, t, error);
        if (!task) {
            return false;
        }
        gone.push_back(task->text);
    }
    std::erase_if(c.tasks,
                  [&](const Task& t) { return std::find(gone.begin(), gone.end(), t.text) != gone.end(); });
    if (yyjson_val* pos = params::get(v, "pos")) {
        yyjson_val *x = yyjson_arr_get(pos, 0), *y = yyjson_arr_get(pos, 1);
        if (yyjson_arr_size(pos) != 2 || !yyjson_is_num(x) || !yyjson_is_num(y) ||
            !(std::abs(yyjson_get_num(x)) <= 1e6) || !(std::abs(yyjson_get_num(y)) <= 1e6)) {
            *error = "'pos' must be [x, y] on the map, y grows downwards";
            return false;
        }
        c.x = static_cast<f32>(std::round(yyjson_get_num(x)));
        c.y = static_cast<f32>(std::round(yyjson_get_num(y)));
    } else if (fresh) {
        place_new(plan, &c);
    }
    return true;
}

VfResult plan_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view title;
    if (!check_keys(p, {"title", "cards", "groups"}, error) ||
        !params::get_str(p, "title", &title, error, false))
        return VF_ERR_INVALID_ARG;
    yyjson_val *cards = params::get(p, "cards"), *groups = params::get(p, "groups");
    if ((cards && !yyjson_is_arr(cards)) || (groups && !yyjson_is_arr(groups))) {
        *error = "'cards' and 'groups' are arrays of objects";
        return VF_ERR_INVALID_ARG;
    }
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    Plan next = e.plan.plan;
    if (params::get(p, "title")) {
        next.title = title;
    }
    usize i, n;
    yyjson_val* v;
    if (groups) {
        yyjson_arr_foreach(groups, i, n, v) {
            std::string_view id, name;
            if (!yyjson_is_obj(v) || !check_keys(v, {"id", "title"}, error) ||
                !params::get_str(v, "id", &id, error, true) ||
                !params::get_str(v, "title", &name, error, true)) {
                *error = std::format("groups[{}]: {}", i, error->empty() ? "not an object" : *error);
                return VF_ERR_INVALID_ARG;
            }
            const auto it = std::find_if(next.groups.begin(), next.groups.end(),
                                         [&](const Group& g) { return g.id == id; });
            if (it != next.groups.end()) {
                it->title = name;
            } else {
                next.groups.push_back({std::string(id), std::string(name)});
            }
        }
    }
    std::vector<std::string> created;
    if (cards) {
        yyjson_arr_foreach(cards, i, n, v) {
            if (!edit_card(next, v, &created, error)) {
                *error = std::format("cards[{}]: {}", i, *error);
                return VF_ERR_INVALID_ARG;
            }
        }
    }
    return commit_plan(e.plan, std::move(next), error) ? done(e, out, &created) : VF_ERR_VALIDATION;
}

VfResult plan_remove(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    bool has = false;
    std::vector<std::string> cards, groups;
    if (!check_keys(p, {"cards", "groups"}, error) || !get_strings(p, "cards", &has, &cards, error) ||
        !get_strings(p, "groups", &has, &groups, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    Plan next = e.plan.plan;
    for (const std::string& id : cards) {
        if (std::erase_if(next.cards, [&](const Card& c) { return c.id == id; }) == 0) {
            *error = std::format("there is no card '{}'", id);
            return VF_ERR_NOT_FOUND;
        }
        for (Card& c : next.cards) {
            std::erase(c.after, id);
        }
    }
    for (const std::string& id : groups) {
        if (std::erase_if(next.groups, [&](const Group& g) { return g.id == id; }) == 0) {
            *error = std::format("there is no group '{}'", id);
            return VF_ERR_NOT_FOUND;
        }
        for (Card& c : next.cards) {
            c.group = c.group == id ? std::string() : c.group;
        }
    }
    return commit_plan(e.plan, std::move(next), error) ? done(e, out) : VF_ERR_VALIDATION;
}

VfResult plan_layout(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    Plan next = e.plan.plan;
    layout(&next);
    return commit_plan(e.plan, std::move(next), error) ? done(e, out) : VF_ERR_VALIDATION;
}

VfResult history(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error, bool forward) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error) || !undo_plan(e.plan, forward, error))
        return VF_ERR_VALIDATION;
    return done(e, out);
}
VfResult plan_undo(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    return history(e, p, out, error, false);
}
VfResult plan_redo(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    return history(e, p, out, error, true);
}

VfResult plan_show(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    bool show = true;
    std::string_view card;
    if (!check_keys(p, {"show", "card"}, error) || !params::get_bool(p, "show", true, &show, error) ||
        !params::get_str(p, "card", &card, error, false))
        return VF_ERR_INVALID_ARG;
    if (!card.empty()) {
        if (!get_open(e, error))
            return VF_ERR_VALIDATION;
        if (!e.plan.plan.find(card)) {
            *error = std::format("there is no card '{}' (plan.info lists them)", card);
            return VF_ERR_NOT_FOUND;
        }
        e.plan.focus = card;
    }
    e.plan.shown = show;
    if (show) { // one page at a time
        e.wiki.shown = e.board.shown = e.stages.shown = false;
    }
    out.begin_object();
    out.key("shown");
    out.boolean(show);
    out.key("path");
    out.string(e.plan.path);
    out.end_object();
    return VF_OK;
}

} // namespace

#define VF_L_STRINGS R"({"type":"array","items":{"type":"string"}})"
#define VF_L_STATUS  R"({"type":"string","enum":["idea","planned","ready","doing","done"]})"

void register_plan_commands(VfEngine& e) {
    constexpr u32 kAi = VF_CMD_FLAG_AI_EXPOSED;
    constexpr const char* kNone = R"({"type":"object","properties":{},"additionalProperties":false})";
    const NativeCommandDesc list[] = {
        {"plan.new", CmdKind::Command, kAi,
         "Starts a project plan: a map of cards with a status, tasks and arrows to what they open. One text "
         "file in the repository of the project; every edit is written to it at once.",
         R"({"type":"object","properties":{"path":{"type":"string","description":"<name>.vfplan.toml"},"title":{"type":"string"}},"required":["path"],"additionalProperties":false})",
         plan_new},
        {"plan.open", CmdKind::Command, kAi, "Opens a project plan (*.vfplan.toml).",
         R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"],"additionalProperties":false})",
         plan_open},
        {"plan.info", CmdKind::Query, kAi,
         "The plan in short: how many cards have each status, groups, and a line per card (tasks: done/all, "
         "waits_for: cards before it that are not done). plan.get tells more about some of them.",
         R"({"type":"object","properties":{"status":)" VF_L_STATUS
         R"(,"group":{"type":"string"}},"additionalProperties":false})",
         plan_info},
        {"plan.get", CmdKind::Query, kAi, "Everything about some cards: tasks, notes, arrows, place.",
         R"({"type":"object","properties":{"cards":)" VF_L_STRINGS
         R"(},"required":["cards"],"additionalProperties":false})",
         plan_get},
        {"plan.next", CmdKind::Query, kAi,
         "What can be worked on now: cards with nothing unfinished before them; those in progress first, "
         "then "
         "ready, then planned.",
         kNone, plan_next},
        {"plan.set", CmdKind::Command, kAi,
         "Adds and changes cards and groups, all as one undo step; an error changes nothing. A card with an "
         "unknown or no id is new (needs a title) and gets a free place. Only given fields change. after: "
         "ids "
         "of the cards that come first (add_after, remove_after change the list). tasks replaces the list "
         "and "
         "keeps the ticks; add_tasks, remove_tasks, done, undone name tasks by exact text or number from 1. "
         "Set status yourself: ticking tasks does not change it.",
         R"({"type":"object","properties":{"title":{"type":"string"},"groups":{"type":"array","items":{"type":"object","properties":{"id":{"type":"string"},"title":{"type":"string"}},"required":["id","title"],"additionalProperties":false}},"cards":{"type":"array","items":{"type":"object","properties":{"id":{"type":"string"},"title":{"type":"string"},"status":)" VF_L_STATUS
         R"(,"group":{"type":"string"},"foundation":{"type":"boolean"},"pos":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2},"notes":{"type":"string"},"after":)" VF_L_STRINGS
         R"(,"add_after":)" VF_L_STRINGS R"(,"remove_after":)" VF_L_STRINGS R"(,"tasks":)" VF_L_STRINGS
         R"(,"add_tasks":)" VF_L_STRINGS R"(,"remove_tasks":)" VF_L_STRINGS R"(,"done":)" VF_L_STRINGS
         R"(,"undone":)" VF_L_STRINGS R"(},"additionalProperties":false}}},"additionalProperties":false})",
         plan_set},
        {"plan.remove", CmdKind::Command, kAi,
         "Removes cards with their arrows, and groups (their cards stay).",
         R"({"type":"object","properties":{"cards":)" VF_L_STRINGS R"(,"groups":)" VF_L_STRINGS
         R"(},"additionalProperties":false})",
         plan_remove},
        {"plan.layout", CmdKind::Command, kAi,
         "Places all cards anew: what comes first is lower, groups are blocks. Moves what people have "
         "arranged by hand: ask first.",
         kNone, plan_layout},
        {"plan.undo", CmdKind::Command, kAi, "Undoes the last change of the plan.", kNone, plan_undo},
        {"plan.redo", CmdKind::Command, kAi, "Repeats what plan.undo took back.", kNone, plan_redo},
        {"plan.show", CmdKind::Control, kAi,
         "Shows the Plan page of the editor window, or with show = false the viewport again. card: selects "
         "it "
         "and brings it to the middle.",
         R"({"type":"object","properties":{"show":{"type":"boolean","default":true},"card":{"type":"string"}},"additionalProperties":false})",
         plan_show},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
