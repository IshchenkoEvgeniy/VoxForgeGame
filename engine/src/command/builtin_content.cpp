// Content packs while the engine runs: content.reload, content.check, content.packs (ADR-091).
#include "app/content_reload.h"
#include "app/engine.h"
#include "command/commands.h"
#include "command/params.h"
#include "core/log.h"

#include <format>
#include <yyjson.h>

namespace vf {
namespace {

void write_names(JsonWriter& out, const char* key, const std::vector<std::string>& names) {
    out.key(key);
    out.begin_array();
    for (const std::string& n : names) {
        out.string(n);
    }
    out.end_array();
}

std::string joined(const std::vector<std::string>& lines) {
    std::string out;
    for (const std::string& l : lines) {
        out += (out.empty() ? "" : "\n") + l;
    }
    return out;
}

bool between_ticks(const VfEngine& e, std::string* error) {
    if (e.tick_open) {
        *error = "content changes only between ticks: not from a system of the game";
        return false;
    }
    if (e.args.content.empty()) {
        *error = "the engine runs without content packs (--content)";
        return false;
    }
    return true;
}

VfResult content_reload(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    if (!between_ticks(e, error)) {
        return VF_ERR_WRONG_PHASE;
    }
    ContentReport r;
    std::vector<std::string> errors;
    const bool ok = reload_content(e, false, &r, &errors);
    e.packs.errors = errors;
    if (!ok) {
        for (const std::string& line : errors) {
            VF_ERROR("content", "{}", line);
        }
        *error = "nothing has changed:\n" + joined(errors);
        return VF_ERR_VALIDATION;
    }
    out.begin_object();
    write_names(out, "added", r.added);
    write_names(out, "lost", r.lost);
    write_names(out, "back", r.back);
    out.key("moved");
    out.u64(r.moved);
    write_names(out, "resources", r.resources);
    out.key("ui_error");
    r.ui_error.empty() ? out.null() : out.string(r.ui_error);
    out.end_object();
    return VF_OK;
}

VfResult content_check(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    if (!between_ticks(e, error)) {
        return VF_ERR_WRONG_PHASE;
    }
    ContentReport r;
    std::vector<std::string> errors;
    const bool ok = reload_content(e, true, &r, &errors);
    out.begin_object();
    out.key("ok");
    out.boolean(ok);
    write_names(out, "errors", errors);
    out.end_object();
    return VF_OK;
}

VfResult content_packs(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!params::check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    out.begin_object();
    out.key("packs");
    out.begin_array();
    for (const world::ContentPack& pack : e.packs.packs) {
        out.begin_object();
        out.key("name");
        out.string(pack.name);
        out.key("version");
        out.string(pack.version);
        out.key("dir");
        out.string(pack.dir);
        out.end_object();
    }
    out.end_array();
    std::vector<std::string> lost;
    for (const world::VoxelType& t : e.voxels.registry.types()) {
        if (t.lost) {
            lost.push_back(t.name);
        }
    }
    write_names(out, "lost", lost);
    out.key("watching");
    out.boolean(e.packs.watch);
    out.key("reloads");
    out.u64(e.packs.reloads);
    write_names(out, "errors", e.packs.errors);
    out.end_object();
    return VF_OK;
}

constexpr const char* kNone = R"({"type":"object","properties":{},"additionalProperties":false})";

} // namespace

void register_content_commands(VfEngine& e) {
    e.commands.add_native(
        {"content.reload", CmdKind::Command, VF_CMD_FLAG_AI_EXPOSED,
         "Reads every kind of content of the packs again (types and models of blocks, textures, terrains, "
         "entity "
         "models, sounds, particles, creatures, tables, resources, screens). All or nothing: with an error "
         "in a "
         "file nothing changes and the error names file and line. Voxels keep their types; those of a type "
         "that "
         "is gone stay as placeholders ('lost') and return with the file ('back'). moved: states renumbered "
         "because their type got other properties. Runs by itself when files change, see content.packs.",
         kNone, content_reload});
    e.commands.add_native({"content.check", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
                           "Checks the files of the content packs as content.reload does, without using "
                           "them: ok and errors with "
                           "file and line. Screens (ui) are not checked, see ui.reload.",
                           kNone, content_check});
    e.commands.add_native(
        {"content.packs", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "The content packs in the order in which they are read (after those they depend on), with versions; "
         "lost: voxel types that only the world still has; watching: files are read again when they change "
         "(the "
         "window, --watch-content); errors: of the last content.reload.",
         kNone, content_packs});
}

} // namespace vf
