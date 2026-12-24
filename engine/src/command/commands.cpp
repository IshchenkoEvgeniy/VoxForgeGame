#include "command/commands.h"

#include "api/engine_api.h"
#include "app/engine.h"
#include "core/log.h"
#include "core/memory.h"
#include "core/profiler.h"
#include "platform/platform.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

std::string_view to_view(VfStr s) {
    return s.ptr ? std::string_view(s.ptr, s.len) : std::string_view();
}

bool valid_command_name(std::string_view name) {
    // "namespace.verb_object", lowercase (docs/rules/rust.md)
    const usize dot = name.find('.');
    if (dot == std::string_view::npos || dot == 0 || dot + 1 >= name.size()) {
        return false;
    }
    return std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.';
    });
}

usize edit_distance(std::string_view a, std::string_view b) {
    std::vector<usize> prev(b.size() + 1), cur(b.size() + 1);
    for (usize j = 0; j <= b.size(); ++j)
        prev[j] = j;
    for (usize i = 1; i <= a.size(); ++i) {
        cur[0] = i;
        for (usize j = 1; j <= b.size(); ++j) {
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1)});
        }
        std::swap(prev, cur);
    }
    return prev[b.size()];
}

} // namespace

std::string params_to_json(yyjson_val* params) {
    if (!params) {
        return "{}";
    }
    usize len = 0;
    char* s = yyjson_val_write(params, 0, &len);
    if (!s) {
        return "{}";
    }
    std::string out(s, len);
    std::free(s);
    return out;
}

const char* cmd_kind_name(CmdKind kind) {
    switch (kind) {
    case CmdKind::Command:
        return "command";
    case CmdKind::Query:
        return "query";
    case CmdKind::Control:
        return "control";
    }
    return "unknown";
}

// ---------------------------------------------------------------------------------- registry

void CommandRegistry::add_native(const NativeCommandDesc& d) {
    CommandEntry& c = m_entries.emplace_back();
    c.name = d.name;
    c.kind = d.kind;
    c.flags = d.flags;
    c.doc = d.doc;
    c.params_schema = d.params_schema;
    c.native = d.handler;
    c.owner = kOwnerEngine;
}

VfResult CommandRegistry::add_game(const VfCommandDesc& desc, u32 owner, std::string* error) {
    if (desc.struct_size < sizeof(VfCommandDesc)) {
        *error = "VfCommandDesc.struct_size too small";
        return VF_ERR_ABI_MISMATCH;
    }
    const std::string name(to_view(desc.name));
    if (!valid_command_name(name)) {
        *error = "command name '" + name + "' must look like 'namespace.verb_object'";
        return VF_ERR_INVALID_ARG;
    }
    if (desc.kind != VF_CMD_KIND_COMMAND && desc.kind != VF_CMD_KIND_QUERY) {
        *error = "command '" + name + "': kind must be VF_CMD_KIND_COMMAND or VF_CMD_KIND_QUERY";
        return VF_ERR_INVALID_ARG;
    }
    if (!desc.apply || !desc.args_type) {
        *error = "command '" + name + "': apply and args_type are required";
        return VF_ERR_INVALID_ARG;
    }
    if (find(name)) {
        *error = "command '" + name + "' is already registered";
        return VF_ERR_ALREADY_EXISTS;
    }
    CommandEntry c;
    if (const VfResult r = reflect::type_from_desc(*desc.args_type, &c.args, error); r != VF_OK) {
        *error = "command '" + name + "': " + *error;
        return r;
    }
    c.name = name;
    c.kind = static_cast<CmdKind>(desc.kind);
    c.flags = desc.flags;
    c.cost = desc.cost_hint == 0 ? VF_COST_CHEAP : desc.cost_hint;
    c.doc = std::string(to_view(desc.doc));
    if (c.doc.empty()) {
        c.doc = c.args.doc;
    }
    c.example_json = std::string(to_view(desc.example_json));
    c.validate = desc.validate;
    c.apply = desc.apply;
    c.user = desc.user;
    c.owner = owner;
    m_entries.push_back(std::move(c));
    return VF_OK;
}

void CommandRegistry::remove_owner(u32 owner) {
    std::erase_if(m_entries, [owner](const CommandEntry& c) { return c.owner == owner; });
}

const CommandEntry* CommandRegistry::find(std::string_view name) const {
    for (const CommandEntry& c : m_entries) {
        if (c.name == name) {
            return &c;
        }
    }
    return nullptr;
}

std::vector<std::string> CommandRegistry::suggest(std::string_view name) const {
    std::vector<std::pair<usize, std::string>> scored;
    for (const CommandEntry& c : m_entries) {
        const usize d = edit_distance(name, c.name);
        const bool prefix = !name.empty() && c.name.starts_with(name.substr(0, name.find('.')));
        if (d <= 3 || (prefix && d <= name.size())) {
            scored.emplace_back(d, c.name);
        }
    }
    std::sort(scored.begin(), scored.end());
    std::vector<std::string> out;
    for (usize i = 0; i < scored.size() && i < 5; ++i) {
        out.push_back(scored[i].second);
    }
    return out;
}

void CommandRegistry::write_schema(const CommandEntry& c, JsonWriter& out) const {
    if (c.native) {
        out.raw(c.params_schema.empty() ? std::string_view("{\"type\":\"object\",\"properties\":{}}")
                                        : std::string_view(c.params_schema));
    } else {
        reflect::write_json_schema(c.args, out);
    }
}

// ---------------------------------------------------------------------------------- journal

bool CommandJournal::open(std::string_view dir, std::string_view file) {
    const std::filesystem::path path =
        std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(dir.data()), dir.size())) /
        file;
#if defined(_WIN32)
    m_file = _wfopen(path.c_str(), L"wb");
#else
    m_file = std::fopen(path.c_str(), "wb");
#endif
    return m_file != nullptr;
}

void CommandJournal::put(std::string& line, bool flush) {
    line += '\n';
    std::fwrite(line.data(), 1, line.size(), m_file);
    if (flush) {
        std::fflush(m_file);
    }
}

void CommandJournal::begin(const JournalHeader& h) {
    if (!m_file) {
        return;
    }
    std::string line = std::format("{{\"format\":\"vfjournal\",\"version\":1,\"seed\":{},\"tick_rate\":{},"
                                   "\"game\":",
                                   h.seed, h.tick_rate);
    json_append_escaped(line, h.game);
    line += ",\"content\":[";
    for (usize i = 0; i < h.content.size(); ++i) {
        line += i == 0 ? "" : ",";
        json_append_escaped(line, h.content[i]);
    }
    line += "]}";
    put(line, true);
}

void CommandJournal::input(u64 run, const std::vector<VfActionState>& states) {
    if (!m_file) {
        return;
    }
    m_line.clear();
    for (const VfActionState& s : states) {
        if (s.flags == 0 && s.x == 0 && s.y == 0) {
            continue;
        }
        m_line += m_line.empty() ? "[" : ",[";
        json_append_escaped(m_line, std::string_view(s.name.ptr, s.name.len));
        std::format_to(std::back_inserter(m_line), ",{},{},{}]", s.flags, s.x, s.y);
    }
    if (m_line == m_input) {
        return;
    }
    m_input = m_line;
    std::string line = std::format("{{\"run\":{},\"input\":[{}]}}", run, m_line);
    put(line, true); // a crash must not take it away: the replay needs the last ticks most
}

void CommandJournal::close(u64 run) {
    if (m_file) {
        std::string line = std::format("{{\"run\":{},\"end\":true}}", run);
        put(line, false);
        std::fclose(m_file);
        m_file = nullptr;
    }
}

void CommandJournal::record(const When& when, std::string_view source, std::string_view name,
                            std::string_view args_json) {
    if (!m_file) {
        return;
    }
    std::string line = std::format("{{\"seq\":{},\"run\":{},\"tick\":{},", ++m_seq, when.run, when.tick);
    line += when.nested ? "\"nested\":true," : "";
    line += when.between ? "\"between\":true," : "";
    line += "\"source\":";
    json_append_escaped(line, source);
    line += ",\"name\":";
    json_append_escaped(line, name);
    line += ",\"args\":";
    line += args_json.empty() ? std::string_view("{}") : args_json;
    line += "}";
    put(line, true);
}

// ---------------------------------------------------------------------------------- execution

VfResult execute_command(VfEngine& e, std::string_view source, std::string_view name, yyjson_val* params,
                         JsonWriter& out, std::string* error) {
    ZoneScopedN("command");
    ZoneName(name.data(), name.size());

    const CommandEntry* c = e.commands.find(name);
    if (!c) {
        const std::vector<std::string> similar = e.commands.suggest(name);
        std::string hint;
        for (const std::string& s : similar) {
            hint += hint.empty() ? s : ", " + s;
        }
        *error = std::format("unknown command '{}'{}{}. Use cmd.list to see all commands", name,
                             hint.empty() ? "" : ". Did you mean: ", hint);
        return VF_ERR_NOT_FOUND;
    }
    if ((c->flags & VF_CMD_FLAG_REQUIRES_PAUSE) && !e.paused) {
        *error = std::format("'{}' requires a paused simulation: call sim.pause first", name);
        return VF_ERR_WRONG_PHASE;
    }
    if (params && !yyjson_is_obj(params) && !yyjson_is_null(params)) {
        *error = std::format("'{}': params must be a JSON object", name);
        return VF_ERR_INVALID_ARG;
    }

    // Copy what we need: a native command may reload the game (game.reload, sim.step with hot
    // reload), which can reallocate the registry and invalidate `c`.
    const CmdKind kind = c->kind;
    const std::string cmd_name = c->name;

    const auto when = [&] {
        return CommandJournal::When{e.ticks_run, e.tick, e.command_depth != 0,
                                    source == "game" && !e.tick_open};
    };

    VfResult r = VF_OK;
    if (c->native) {
        e.command_source = std::string(source); // model history: who made the change
        e.command_name = cmd_name;
        e.command_depth += kind == CmdKind::Command ? 1 : 0;
        r = c->native(e, params, out, error);
        e.command_depth -= kind == CmdKind::Command ? 1 : 0;
        if (r == VF_OK && kind == CmdKind::Command) {
            e.journal.record(when(), source, cmd_name, params_to_json(params));
        }
    } else {
        // Game command: no hot reload until it returns (it holds dll function pointers).
        const bool was_in_command = e.in_command;
        e.in_command = true;
        const reflect::TypeInfo& args_type = c->args;
        const usize size = args_type.size == 0 ? 1 : args_type.size;
        void* args = mem::alloc(size, args_type.align, mem::Tag::Core);
        if (!reflect::decode_json(args_type, params, args, error)) {
            r = VF_ERR_VALIDATION;
        } else {
            VfCmdCtx ctx;
            ctx.engine = &e;
            ctx.sys.engine = &e;
            ctx.sys.rng_key = std::hash<std::string_view>{}(cmd_name);
            ctx.sys.tick = e.tick;
            ctx.sys.cmds = &e.command_buffer; // direct mode: changes are visible immediately
            api::set_last_error("");
            if (c->validate) {
                r = c->validate(&ctx, args, c->user);
            }
            if (r == VF_OK) {
                VfJsonWriter w;
                w.engine = &e;
                r = c->apply(&ctx, args, &w, c->user);
                if (r == VF_OK) {
                    if (w.json.empty()) {
                        out.null();
                    } else {
                        out.raw(w.json.str());
                    }
                }
            }
            if (r != VF_OK) {
                *error = api::last_error_copy();
                if (error->empty()) {
                    *error = std::format("'{}' failed with error {}", cmd_name, r);
                }
            } else if (kind == CmdKind::Command) {
                JsonWriter canonical;
                reflect::encode_json(args_type, args, canonical);
                e.journal.record(when(), source, cmd_name, canonical.str());
            }
        }
        mem::free(args, size, mem::Tag::Core);
        e.in_command = was_in_command;
    }

    if (r != VF_OK) {
        VF_DEBUG("command", "{} '{}' from {} failed: {}", cmd_kind_name(kind), cmd_name, source, *error);
    } else if (kind == CmdKind::Command) {
        VF_DEBUG("command", "command '{}' from {} applied at tick {}", cmd_name, source, e.tick);
    }
    return r;
}

} // namespace vf
