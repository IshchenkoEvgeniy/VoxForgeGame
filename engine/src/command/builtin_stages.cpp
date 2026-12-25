// The stages of the game: stages.* (ADR-096). docs/architecture/11-voxel-editor.md, "Этапы игры".
#include "app/engine.h"
#include "app/stages_doc.h"
#include "command/commands.h"
#include "command/params.h"
#include "wiki/wiki.h"

#include <algorithm>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

using params::check_keys;
using stages::kNever;
using stages::Stage;

bool get_open(VfEngine& e, std::string* error) {
    if (!e.stages.open) {
        *error = "no stages are open: call stages.open first";
        return false;
    }
    if (!refresh_stages(e, error)) {
        *error = std::format("the file was changed and is broken, correct it first: {}", *error);
        return false;
    }
    return true;
}

void write_strings(JsonWriter& out, const char* key, const std::vector<std::string>& list) {
    out.key(key);
    out.begin_array();
    for (const std::string& s : list) {
        out.string(s);
    }
    out.end_array();
}

void write_problems(const StagesRuntime& r, u32 stage, bool all, JsonWriter& out) {
    out.key("problems");
    out.begin_array();
    for (const stages::Problem& p : r.result.problems) {
        if (all || p.stage == stage) {
            out.begin_object();
            if (all && p.stage != kNever) {
                out.key("stage");
                out.string(r.stages.list[p.stage].id);
            }
            out.key("kind");
            out.string(p.hole ? "hole" : "mistake");
            out.key("problem");
            out.string(p.text());
            if (!p.entry.empty()) {
                out.key("entry");
                out.string(p.entry);
            }
            out.end_object();
        }
    }
    out.end_array();
}

std::vector<std::string> of_stage(const auto& map, u32 stage) {
    std::vector<std::string> out;
    for (const auto& [id, v] : map) {
        u32 at = 0;
        if constexpr (requires { v.stage; }) {
            at = v.stage;
        } else {
            at = v;
        }
        if (at == stage) {
            out.push_back(id);
        }
    }
    return out;
}

void write_stage(const StagesRuntime& r, u32 i, bool full, JsonWriter& out) {
    const Stage& g = r.stages.list[i];
    out.begin_object();
    out.key("id");
    out.string(g.id);
    out.key("title");
    out.string(g.title);
    out.key("goal");
    out.string(g.goal);
    write_strings(out, "start", g.start);
    write_strings(out, "things", g.things);
    write_strings(out, "enemies", g.enemies);
    const std::vector<std::string> got = of_stage(r.result.things, i), quests = of_stage(r.result.quests, i);
    if (full) {
        write_strings(out, "can_be_got", got);
        write_strings(out, "quests", quests);
        write_problems(r, i, false, out);
    } else {
        out.key("can_be_got");
        out.u64(got.size());
        out.key("quests");
        out.u64(quests.size());
    }
    out.end_object();
}

void write_summary(const StagesRuntime& r, JsonWriter& out) {
    out.key("path");
    out.string(r.path);
    out.key("title");
    out.string(r.stages.title);
    const auto holes = std::count_if(r.result.problems.begin(), r.result.problems.end(),
                                     [](const stages::Problem& p) { return p.hole; });
    out.key("mistakes");
    out.u64(r.result.problems.size() - static_cast<usize>(holes));
    out.key("holes");
    out.u64(static_cast<u64>(holes));
}

VfResult done(VfEngine& e, JsonWriter& out) {
    out.begin_object();
    write_summary(e.stages, out);
    out.key("stages");
    out.begin_array();
    for (u32 i = 0; i < e.stages.stages.list.size(); ++i) {
        write_stage(e.stages, i, false, out);
    }
    out.end_array();
    write_strings(out, "never", of_stage(e.stages.result.things, kNever));
    out.end_object();
    return VF_OK;
}

VfResult stages_open(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view path;
    if (!check_keys(p, {"path"}, error) || !params::get_str(p, "path", &path, error, true))
        return VF_ERR_INVALID_ARG;
    return open_stages(e, path, error) ? done(e, out) : VF_ERR_VALIDATION;
}

VfResult stages_info(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    return get_open(e, error) ? done(e, out) : VF_ERR_VALIDATION;
}

bool index_of(const VfEngine& e, std::string_view id, u32* out, std::string* error) {
    const Stage* g = e.stages.stages.find(id);
    if (!g) {
        *error = std::format("there is no stage '{}' (stages.info lists them)", id);
        return false;
    }
    *out = static_cast<u32>(g - e.stages.stages.list.data());
    return true;
}

VfResult stages_get(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view id;
    u32 at = 0;
    if (!check_keys(p, {"stage"}, error) || !params::get_str(p, "stage", &id, error, true))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    if (!index_of(e, id, &at, error))
        return VF_ERR_NOT_FOUND;
    write_stage(e.stages, at, true, out);
    return VF_OK;
}

// On which stage a thing belongs and why: the way it is got, and the same of what that needs.
VfResult stages_why(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view id;
    if (!check_keys(p, {"thing"}, error) || !params::get_str(p, "thing", &id, error, true))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    const auto& things = e.stages.result.things;
    if (!things.contains(id)) {
        *error = std::format("the content has no '{}'", id);
        return VF_ERR_NOT_FOUND;
    }
    std::vector<std::string> todo = {std::string(id)};
    out.begin_object();
    out.key("chain");
    out.begin_array();
    for (usize i = 0; i < todo.size() && i < 60; ++i) {
        const auto it = things.find(todo[i]);
        if (it == things.end()) {
            continue; // a quest
        }
        const stages::Thing& t = it->second;
        out.begin_object();
        out.key("thing");
        out.string(it->first);
        out.key("stage");
        t.stage == kNever ? out.null() : out.string(e.stages.stages.list[t.stage].id);
        out.key("how");
        out.string(t.how);
        write_strings(out, "needs", t.needs);
        out.end_object();
        for (const std::string& n : t.needs) {
            if (std::find(todo.begin(), todo.end(), n) == todo.end()) {
                todo.push_back(n);
            }
        }
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

// A list given whole, or with add_ and remove_ before its name.
bool edit_list(yyjson_val* v, const std::string& name, std::vector<std::string>* list, std::string* error) {
    for (const char* how : {"", "add_", "remove_"}) {
        yyjson_val* a = params::get(v, (how + name).c_str());
        if (!a) {
            continue;
        }
        if (!yyjson_is_arr(a)) {
            *error = std::format("'{}{}' must be an array of strings", how, name);
            return false;
        }
        if (!how[0]) {
            list->clear();
        }
        usize i, n;
        yyjson_val* x;
        yyjson_arr_foreach(a, i, n, x) {
            if (!yyjson_is_str(x)) {
                *error = std::format("'{}{}' must be an array of strings", how, name);
                return false;
            }
            std::string id(yyjson_get_str(x), yyjson_get_len(x));
            id = id.substr(id.find('/') == std::string::npos ? 0 : id.find('/') + 1); // "items/stick" too
            std::erase(*list, id);
            if (how[0] != 'r') {
                list->push_back(std::move(id));
            }
        }
    }
    return true;
}

bool edit_stage(stages::Stages& s, yyjson_val* v, std::string* error) {
    std::string_view id, title, goal, before;
    if (!yyjson_is_obj(v)) {
        *error = "not an object";
        return false;
    }
    if (!check_keys(v,
                    {"id", "title", "goal", "before", "start", "add_start", "remove_start", "things",
                     "add_things", "remove_things", "enemies", "add_enemies", "remove_enemies"},
                    error) ||
        !params::get_str(v, "id", &id, error, true) || !params::get_str(v, "title", &title, error, false) ||
        !params::get_str(v, "goal", &goal, error, false) ||
        !params::get_str(v, "before", &before, error, false)) {
        return false;
    }
    if (!s.find(id)) {
        if (title.empty()) {
            *error = std::format("there is no stage '{}'; a new one needs a title", id);
            return false;
        }
        s.list.emplace_back().id = id;
    }
    usize at = static_cast<usize>(s.find(id) - s.list.data());
    Stage g = s.list[at];
    g.title = params::get(v, "title") ? std::string(title) : g.title;
    g.goal = params::get(v, "goal") ? std::string(goal) : g.goal;
    if (!edit_list(v, "start", &g.start, error) || !edit_list(v, "things", &g.things, error) ||
        !edit_list(v, "enemies", &g.enemies, error)) {
        return false;
    }
    s.list.erase(s.list.begin() + static_cast<std::ptrdiff_t>(at));
    if (params::get(v, "before")) {
        const Stage* next = s.find(before);
        if (!next && !before.empty()) {
            *error = std::format("there is no other stage '{}'", before);
            return false;
        }
        at = next ? static_cast<usize>(next - s.list.data()) : s.list.size(); // "": the last
    }
    s.list.insert(s.list.begin() + static_cast<std::ptrdiff_t>(at), std::move(g));
    return true;
}

VfResult stages_set(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    yyjson_val* list = params::get(p, "stages");
    if (!check_keys(p, {"stages"}, error))
        return VF_ERR_INVALID_ARG;
    if (!yyjson_is_arr(list)) {
        *error = "'stages' is an array of objects";
        return VF_ERR_INVALID_ARG;
    }
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    stages::Stages next = e.stages.stages;
    usize i, n;
    yyjson_val* v;
    yyjson_arr_foreach(list, i, n, v) {
        if (!edit_stage(next, v, error)) {
            *error = std::format("stages[{}]: {}", i, *error);
            return VF_ERR_INVALID_ARG;
        }
    }
    return commit_stages(e, std::move(next), error) ? done(e, out) : VF_ERR_VALIDATION;
}

VfResult stages_remove(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view id;
    u32 at = 0;
    if (!check_keys(p, {"stage"}, error) || !params::get_str(p, "stage", &id, error, true))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    if (!index_of(e, id, &at, error))
        return VF_ERR_NOT_FOUND;
    stages::Stages next = e.stages.stages;
    next.list.erase(next.list.begin() + at);
    return commit_stages(e, std::move(next), error) ? done(e, out) : VF_ERR_VALIDATION;
}

VfResult stages_check(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    if (!get_open(e, error))
        return VF_ERR_VALIDATION;
    out.begin_object();
    write_summary(e.stages, out);
    write_problems(e.stages, 0, true, out);
    out.end_object();
    return VF_OK;
}

VfResult history(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error, bool forward) {
    if (!check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    return get_open(e, error) && undo_stages(e, forward, error) ? done(e, out) : VF_ERR_VALIDATION;
}
VfResult stages_undo(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    return history(e, p, out, error, false);
}
VfResult stages_redo(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    return history(e, p, out, error, true);
}

VfResult stages_show(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    bool show = true;
    std::string_view id;
    u32 at = 0;
    if (!check_keys(p, {"show", "stage"}, error) || !params::get_bool(p, "show", true, &show, error) ||
        !params::get_str(p, "stage", &id, error, false))
        return VF_ERR_INVALID_ARG;
    if (!id.empty()) {
        if (!get_open(e, error))
            return VF_ERR_VALIDATION;
        if (!index_of(e, id, &at, error))
            return VF_ERR_NOT_FOUND;
        e.stages.focus = id;
    }
    e.stages.shown = show;
    if (show) { // one page at a time
        e.plan.shown = e.wiki.shown = e.board.shown = false;
    }
    out.begin_object();
    out.key("shown");
    out.boolean(show);
    out.key("path");
    out.string(e.stages.path);
    out.end_object();
    return VF_OK;
}

} // namespace

#define VF_S_STRINGS R"({"type":"array","items":{"type":"string"}})"
#define VF_S_LIST(name)                                                                                      \
    R"(")" name R"(":)" VF_S_STRINGS R"(,"add_)" name R"(":)" VF_S_STRINGS R"(,"remove_)" name               \
    R"(":)" VF_S_STRINGS

void register_stages_commands(VfEngine& e) {
    constexpr u32 kAi = VF_CMD_FLAG_AI_EXPOSED;
    constexpr const char* kNone = R"({"type":"object","properties":{},"additionalProperties":false})";
    constexpr const char* kStage =
        R"({"type":"object","properties":{"stage":{"type":"string"}},"required":["stage"],"additionalProperties":false})";
    const NativeCommandDesc list[] = {
        {"stages.open", CmdKind::Command, kAi,
         "Opens the stages of the game (*.vfstages.toml): wood, stone, copper... with the encyclopedia and "
         "the "
         "board of quests they are computed from.",
         R"({"type":"object","properties":{"path":{"type":"string"}},"required":["path"],"additionalProperties":false})",
         stages_open},
        {"stages.info", CmdKind::Query, kAi,
         "The stages in order: goal, what each begins with (start), what should be got on it (things), new "
         "enemies, how many things can really be got first there and how many quests. never: things nobody "
         "can "
         "get.",
         kNone, stages_info},
        {"stages.get", CmdKind::Query, kAi,
         "Everything about one stage: all things that can first be got on it, its quests, what is wrong.",
         kStage, stages_get},
        {"stages.why", CmdKind::Query, kAi,
         "Why a thing belongs to its stage: the row that gives it, what that needs, and the same of those.",
         R"({"type":"object","properties":{"thing":{"type":"string"}},"required":["thing"],"additionalProperties":false})",
         stages_why},
        {"stages.set", CmdKind::Command, kAi,
         "Adds and changes stages, one undo step; an error changes nothing. start: things a stage begins "
         "with, "
         "made on the one before it: all that needs them comes no earlier. things: should be got here for "
         "the "
         "first time, checked. before: the stage to stand before, \"\" the last.",
         R"({"type":"object","properties":{"stages":{"type":"array","items":{"type":"object","properties":{"id":{"type":"string"},"title":{"type":"string"},"goal":{"type":"string"},"before":{"type":"string"},)" VF_S_LIST(
             "start") "," VF_S_LIST("things") "," VF_S_LIST("enemies") R"(},"required":["id"],"additionalProperties":false}}},"required":["stages"],"additionalProperties":false})",
         stages_set},
        {"stages.remove", CmdKind::Command, kAi, "Removes a stage; what was on it moves to the others.",
         kStage, stages_remove},
        {"stages.check", CmdKind::Query, kAi,
         "Mistakes: a thing that can be got too early, only later or never, a quest that gives too early or "
         "cannot be done. Holes: no goal, enemies, quests or things on a stage, things not in the game yet.",
         kNone, stages_check},
        {"stages.undo", CmdKind::Command, kAi, "Undoes the last change of the stages.", kNone, stages_undo},
        {"stages.redo", CmdKind::Command, kAi, "Repeats what stages.undo took back.", kNone, stages_redo},
        {"stages.show", CmdKind::Control, kAi,
         "Shows the page of the stages in the editor window, or with show = false the viewport again.",
         R"({"type":"object","properties":{"show":{"type":"boolean","default":true},"stage":{"type":"string"}},"additionalProperties":false})",
         stages_show},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
