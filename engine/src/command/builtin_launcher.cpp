// The launcher of a project: launcher.* (ADR-060). docs/architecture/11-voxel-editor.md, "Лаунчер".
#include "app/engine.h"
#include "command/commands.h"
#include "command/params.h"
#include "platform/platform.h"

#include <algorithm>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

using State = LauncherRuntime::State;

bool get_item(VfEngine& e, yyjson_val* p, usize* item, std::string* error) {
    if (!e.launcher.open) {
        *error = "no launcher: start the engine with --launcher <file>.vflaunch.toml";
        return false;
    }
    yyjson_val* v = params::get(p, "id");
    const std::string id = yyjson_is_str(v) ? yyjson_get_str(v) : "";
    *item = e.launcher.index(id);
    if (*item == ~usize{0}) {
        std::string all;
        for (const launcher::Item& i : e.launcher.board.items) {
            all += (all.empty() ? "" : ", ") + i.id;
        }
        *error = std::format("no item '{}' (there are: {})", id, all);
        return false;
    }
    return true;
}

void write_item(const VfEngine& e, usize i, bool full, JsonWriter& out) {
    const launcher::Item& it = e.launcher.board.items[i];
    const LauncherRuntime::Run& r = e.launcher.runs[i];
    out.begin_object();
    out.key("id");
    out.string(it.id);
    if (full) {
        out.key("title");
        out.string(it.title);
        out.key("group");
        out.string(it.group);
        out.key("doc");
        out.string(it.doc);
        if (it.open.empty()) {
            out.key("command");
            out.begin_array();
            for (const std::string& a : it.command) {
                out.string(a);
            }
            out.end_array();
        } else {
            out.key("open");
            out.string(it.open);
        }
    }
    out.key("state");
    out.string(launcher_state_name(r.state));
    if (r.state != State::Idle) {
        const u64 end = r.process ? platform::now_ns() : r.ended_ns;
        out.key("seconds");
        out.f64(static_cast<f64>(end - r.started_ns) / 1e9);
        out.key("log");
        out.string(r.log_path);
        if (!r.process) {
            out.key("exit_code");
            out.i64(r.exit_code);
        }
    }
    out.end_object();
}

VfResult launcher_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {}, error))
        return VF_ERR_INVALID_ARG;
    if (!e.launcher.open) {
        *error = "no launcher: start the engine with --launcher <file>.vflaunch.toml";
        return VF_ERR_NOT_FOUND;
    }
    e.launcher.poll();
    out.begin_object();
    out.key("title");
    out.string(e.launcher.board.title);
    out.key("path");
    out.string(e.launcher.path);
    out.key("items");
    out.begin_array();
    for (usize i = 0; i < e.launcher.board.items.size(); ++i) {
        write_item(e, i, true, out);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult run_item(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    usize i = 0;
    if (!params::check_keys(p, {"id"}, error))
        return VF_ERR_INVALID_ARG;
    if (!get_item(e, p, &i, error))
        return VF_ERR_NOT_FOUND;
    if (!launcher_run(e.launcher, i, error))
        return VF_ERR_INVALID_ARG;
    write_item(e, i, false, out);
    return VF_OK;
}

VfResult stop_item(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    usize i = 0;
    bool force = false;
    if (!params::check_keys(p, {"id", "force"}, error) || !params::get_bool(p, "force", false, &force, error))
        return VF_ERR_INVALID_ARG;
    if (!get_item(e, p, &i, error))
        return VF_ERR_NOT_FOUND;
    if (!launcher_stop(e.launcher, i, force, error))
        return VF_ERR_INVALID_ARG;
    write_item(e, i, false, out);
    return VF_OK;
}

VfResult item_log(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    usize i = 0;
    if (!params::check_keys(p, {"id", "lines"}, error))
        return VF_ERR_INVALID_ARG;
    yyjson_val* v = params::get(p, "lines");
    if (v && !(yyjson_is_uint(v) && yyjson_get_uint(v) >= 1 && yyjson_get_uint(v) <= 2000)) {
        *error = "'lines' must be 1..2000";
        return VF_ERR_INVALID_ARG;
    }
    if (!get_item(e, p, &i, error))
        return VF_ERR_NOT_FOUND;
    e.launcher.poll();
    const std::vector<std::string> lines = launcher_log(e.launcher, i, v ? yyjson_get_uint(v) : 60);
    out.begin_object();
    out.key("state");
    out.string(launcher_state_name(e.launcher.runs[i].state));
    out.key("lines");
    out.begin_array();
    for (const std::string& s : lines) {
        out.string(s);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

} // namespace

void register_launcher_commands(VfEngine& e) {
    constexpr u32 kAi = VF_CMD_FLAG_AI_EXPOSED;
    const NativeCommandDesc list[] = {
        {"launcher.list", CmdKind::Query, kAi,
         "What the launcher of the project can start (the game, the editor, tests) and how each is doing: "
         "idle, running, done, failed, stopped.",
         R"({"type":"object","properties":{},"additionalProperties":false})", launcher_list},
        {"launcher.run", CmdKind::Control, kAi,
         "Starts an item of the launcher and returns at once: ask launcher.list or launcher.log how it goes. "
         "Only what the file of the launcher lists can be started.",
         R"({"type":"object","properties":{"id":{"type":"string"}},"required":["id"],"additionalProperties":false})",
         run_item},
        {"launcher.stop", CmdKind::Control, kAi,
         "Stops an item. A window is asked to close and may ask about unsaved work; force ends it at once "
         "with everything it started, unsaved work is lost.",
         R"({"type":"object","properties":{"id":{"type":"string"},"force":{"type":"boolean","default":false}},"required":["id"],"additionalProperties":false})",
         stop_item},
        {"launcher.log", CmdKind::Query, kAi, "The last lines an item of the launcher has written.",
         R"({"type":"object","properties":{"id":{"type":"string"},"lines":{"type":"integer","minimum":1,"maximum":2000,"default":60}},"required":["id"],"additionalProperties":false})",
         item_log},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
