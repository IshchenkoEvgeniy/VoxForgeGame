#include "app/replay.h"

#include "app/engine.h"
#include "core/log.h"
#include "platform/platform.h"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

constexpr usize kMaxJournal = usize{1} << 30;

std::string_view text_of(yyjson_val* v) {
    return yyjson_is_str(v) ? std::string_view(yyjson_get_str(v), yyjson_get_len(v)) : std::string_view();
}

std::string json_of(yyjson_val* v) {
    usize size = 0;
    char* text = v ? yyjson_val_write(v, 0, &size) : nullptr;
    std::string out = text ? std::string(text, size) : std::string("{}");
    std::free(text);
    return out;
}

// Commands of the engine that change the world or what the game sees. Editors and files are left out.
bool plays(std::string_view name) {
    if (name == "world.save" || name == "ui.reload") {
        return false;
    }
    constexpr std::string_view kGroups[] = {"world.",  "entity.", "resource.", "mode.",    "input.",
                                            "events.", "ui.",     "creature.", "content.", "saves."};
    return std::ranges::any_of(kGroups, [&](std::string_view g) { return name.starts_with(g); });
}

void fail(ReplayRuntime& r, const ReplayEntry& c, const std::string& error) {
    const std::string text = std::format("tick {}: '{}' {}: {}", c.run, c.name, c.args, error);
    VF_ERROR("replay", "{}", text);
    if (r.failed++ == 0) {
        r.first_failure = text;
    }
}

} // namespace

bool read_journal(std::string_view path, ReplayRuntime* out, std::string* error) {
    std::string text;
    if (!platform::file_read_all(path, &text, kMaxJournal, error)) {
        return false;
    }
    ReplayRuntime r;
    r.path = platform::path_absolute(path);
    usize line_number = 0;
    for (usize at = 0; at < text.size();) {
        const usize end = std::min(text.find('\n', at), text.size());
        const std::string_view line(text.data() + at, end - at);
        const bool cut = end == text.size(); // the engine died while it wrote this line
        at = end + 1;
        ++line_number;
        if (line.empty()) {
            continue;
        }
        yyjson_doc* doc = yyjson_read(line.data(), line.size(), 0);
        yyjson_val* v = yyjson_doc_get_root(doc);
        if (!yyjson_is_obj(v)) {
            yyjson_doc_free(doc);
            if (cut) {
                r.notes.push_back("the last line of the journal is cut off");
                break;
            }
            *error = std::format("{}:{}: not a line of a command journal", path, line_number);
            return false;
        }
        if (line_number == 1) {
            const u64 version = yyjson_get_uint(yyjson_obj_get(v, "version"));
            if (text_of(yyjson_obj_get(v, "format")) != "vfjournal" || version != 1) {
                *error = std::format("{} is no journal that can be replayed (format vfjournal, version 1): "
                                     "it was written by an older or newer engine",
                                     path);
                yyjson_doc_free(doc);
                return false;
            }
            r.header.seed = yyjson_get_uint(yyjson_obj_get(v, "seed"));
            r.header.tick_rate = static_cast<u32>(yyjson_get_uint(yyjson_obj_get(v, "tick_rate")));
            r.header.game = text_of(yyjson_obj_get(v, "game"));
            size_t i, n;
            yyjson_val* pack;
            yyjson_arr_foreach(yyjson_obj_get(v, "content"), i, n, pack) {
                r.header.content.emplace_back(text_of(pack));
            }
            yyjson_doc_free(doc);
            if (r.header.tick_rate == 0 || r.header.tick_rate > 1000) {
                *error = std::format("{}: tick_rate {} is not in 1..1000", path, r.header.tick_rate);
                return false;
            }
            continue;
        }
        ReplayEntry c;
        c.run = yyjson_get_uint(yyjson_obj_get(v, "run"));
        r.end_run = std::max(r.end_run, c.run);
        if (yyjson_get_bool(yyjson_obj_get(v, "end"))) {
            r.complete = true;
        } else if (yyjson_get_bool(yyjson_obj_get(v, "crash"))) {
            // Added by the crash report: only how far to go.
        } else if (yyjson_val* input = yyjson_obj_get(v, "input")) {
            c.kind = ReplayEntry::Kind::Input;
            c.args = json_of(input);
            r.entries.push_back(std::move(c));
        } else if (!yyjson_get_bool(yyjson_obj_get(v, "nested"))) { // its outer command does it again
            c.source = text_of(yyjson_obj_get(v, "source"));
            c.name = text_of(yyjson_obj_get(v, "name"));
            c.args = json_of(yyjson_obj_get(v, "args"));
            if (c.source == "game") {
                c.kind = ReplayEntry::Kind::Submitted;
            }
            if (c.name == "world.load") {
                r.notes.push_back(
                    std::format("tick {}: loads {}: the save must be as it was", c.run, c.args));
            }
            if (c.kind == ReplayEntry::Kind::Command || yyjson_get_bool(yyjson_obj_get(v, "between"))) {
                r.entries.push_back(std::move(c));
            }
        }
        yyjson_doc_free(doc);
    }
    if (line_number == 0) {
        *error = std::format("{} is empty", path);
        return false;
    }
    if (!r.complete) {
        r.notes.push_back("the journal has no end: the engine that wrote it did not close in order");
    }
    r.playing = true;
    *out = std::move(r);
    return true;
}

void replay_commands(VfEngine& e) {
    ReplayRuntime& r = e.replay;
    if (!r.playing) {
        return;
    }
    while (r.next < r.entries.size() && r.entries[r.next].run <= e.ticks_run) {
        const ReplayEntry& c = r.entries[r.next++];
        if (c.kind == ReplayEntry::Kind::Input) {
            continue; // of a tick that is over
        }
        if (c.kind == ReplayEntry::Kind::Submitted) { // in a menu that stops the ticks
            apply_pending_commands(e);
            continue;
        }
        const CommandEntry* known = e.commands.find(c.name);
        if (known && known->native && !plays(c.name)) {
            ++r.skipped;
            continue;
        }
        yyjson_doc* doc = yyjson_read(c.args.data(), c.args.size(), 0);
        JsonWriter out;
        std::string error;
        const VfResult done = execute_command(e, c.source, c.name, yyjson_doc_get_root(doc), out, &error);
        yyjson_doc_free(doc);
        ++r.played;
        if (done != VF_OK) {
            fail(r, c, error);
        }
    }
    if (e.ticks_run >= r.end_run) {
        r.playing = false;
        e.paused = true;
        VF_INFO("replay", "the end of {}: tick {}, {} commands, {} failed", r.path, e.tick, r.played,
                r.failed);
    }
}

void replay_input(VfEngine& e) {
    ReplayRuntime& r = e.replay;
    if (!r.playing) {
        return;
    }
    if (r.next < r.entries.size() && r.entries[r.next].run == e.ticks_run &&
        r.entries[r.next].kind == ReplayEntry::Kind::Input) {
        const std::string& args = r.entries[r.next++].args;
        yyjson_doc* doc = yyjson_read(args.data(), args.size(), 0);
        r.input.clear();
        size_t i, n;
        yyjson_val* s;
        yyjson_arr_foreach(yyjson_doc_get_root(doc), i, n, s) {
            r.input.push_back({std::string(text_of(yyjson_arr_get(s, 0))),
                               static_cast<u32>(yyjson_get_uint(yyjson_arr_get(s, 1))),
                               static_cast<f32>(yyjson_get_num(yyjson_arr_get(s, 2))),
                               static_cast<f32>(yyjson_get_num(yyjson_arr_get(s, 3)))});
        }
        yyjson_doc_free(doc);
    }
    for (usize i = 0; i < e.input.actions().size(); ++i) {
        const auto it = std::ranges::find(r.input, e.input.actions()[i].name, &ReplayRuntime::Held::name);
        const bool held = it != r.input.end();
        e.input.set_state(i, held ? it->flags : 0u, held ? it->x : 0.0f, held ? it->y : 0.0f);
    }
}

} // namespace vf
