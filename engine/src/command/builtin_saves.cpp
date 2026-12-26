// The worlds of the player: saves.* (docs/architecture/08-persistence-content.md, "Миры игрока"; ADR-101).
#include "app/engine.h"
#include "app/saves.h"
#include "command/commands.h"
#include "command/params.h"

#include <yyjson.h>

namespace vf {
namespace {

using params::check_keys;

// The player reads the error in core:saves; the list there is always the one on the disk.
VfResult finish(VfEngine& e, VfResult r, const std::string& error) {
    e.saves.error = r == VF_OK ? std::string() : error;
    show_saves(e);
    return r;
}

void answer(JsonWriter& out, std::string_view id) {
    out.begin_object();
    out.key("id");
    out.string(id);
    out.end_object();
}

bool short_text(yyjson_val* p, const char* key, bool needed, std::string_view* to, std::string* error) {
    if (!params::get_str(p, key, to, error, needed)) {
        return false;
    }
    if (to->size() > 200 || (needed && to->empty())) {
        *error = std::string("'") + key + "' must have 1..200 bytes";
        return false;
    }
    return true;
}

VfResult saves_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view kind = e.saves.kind;
    if (!check_keys(p, {"kind"}, error) || !params::get_str(p, "kind", &kind, error, false)) {
        return VF_ERR_INVALID_ARG;
    }
    if (params::get(p, "kind")) {
        e.saves.kind = kind;
    }
    show_saves(e);
    out.begin_object();
    out.key("dir");
    out.string(saves_dir(e));
    out.key("opened");
    out.string(e.saves.opened);
    out.key("saves");
    out.begin_array();
    for (const SaveInfo& s : list_saves(e, e.saves.kind)) {
        out.begin_object();
        for (const auto& [key, value] : {std::pair{"id", &s.id},
                                         {"title", &s.title},
                                         {"kind", &s.kind},
                                         {"note", &s.note},
                                         {"created", &s.created},
                                         {"saved", &s.saved}}) {
            out.key(key);
            out.string(*value);
        }
        out.key("minutes");
        out.u64(s.minutes);
        out.key("playable");
        out.boolean(s.playable);
        out.key("backup");
        out.boolean(s.backup);
        out.key("picture");
        out.boolean(s.picture);
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult saves_new(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view title, kind, note;
    if (!check_keys(p, {"title", "kind", "note"}, error) || !short_text(p, "title", true, &title, error) ||
        !short_text(p, "kind", false, &kind, error) || !short_text(p, "note", false, &note, error)) {
        return VF_ERR_INVALID_ARG;
    }
    std::string id;
    if (const VfResult r = finish(e, new_save(e, title, kind, note, &id, error), *error); r != VF_OK) {
        return r;
    }
    answer(out, id);
    return VF_OK;
}

template <auto Do> VfResult with_id(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view id;
    if (!check_keys(p, {"id"}, error) || !params::get_str(p, "id", &id, error, true)) {
        return VF_ERR_INVALID_ARG;
    }
    if (const VfResult r = finish(e, Do(e, id, error), *error); r != VF_OK) {
        return r;
    }
    answer(out, id);
    return VF_OK;
}

VfResult saves_rename(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view id, title;
    if (!check_keys(p, {"id", "title"}, error) || !params::get_str(p, "id", &id, error, true) ||
        !short_text(p, "title", true, &title, error)) {
        return VF_ERR_INVALID_ARG;
    }
    if (const VfResult r = finish(e, rename_save(e, id, title, error), *error); r != VF_OK) {
        return r;
    }
    answer(out, id);
    return VF_OK;
}

} // namespace

void register_saves_commands(VfEngine& e) {
    constexpr const char* kId =
        R"({"type":"object","properties":{"id":{"type":"string","description":"see saves.list"}},"required":["id"],"additionalProperties":false})";
    const NativeCommandDesc list[] = {
        {"saves.list", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
         "The worlds of the player, the last played first: folders with a save, a title, a date, the minutes "
         "of "
         "play and a picture. kind: only those (kept for the resource core:saves, which screens show; \"\": "
         "all). In a window they lie in the player's folder, headless in <log dir>/saves.",
         R"({"type":"object","properties":{"kind":{"type":"string"}},"additionalProperties":false})",
         saves_list},
        {"saves.new", CmdKind::Command, VF_CMD_FLAG_AI_EXPOSED,
         "Makes the running world a new one of the list and saves it in the background. From then on "
         "world.save without a path and world.autosave go there and keep date, minutes and picture. kind and "
         "note belong to the game: which mode it is, what to show under the title.",
         R"({"type":"object","properties":{"title":{"type":"string"},"kind":{"type":"string"},"note":{"type":"string"}},"required":["title"],"additionalProperties":false})",
         saves_new},
        {"saves.load", CmdKind::Command, VF_CMD_FLAG_AI_EXPOSED,
         "Opens a world of the list like world.load with allow_missing, and keeps it as it was as its "
         "backup. "
         "After an error (also in core:saves) the running world stays.",
         kId, with_id<open_save>},
        {"saves.rename", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED, "Another title; the id stays.",
         R"({"type":"object","properties":{"id":{"type":"string"},"title":{"type":"string"}},"required":["id","title"],"additionalProperties":false})",
         saves_rename},
        {"saves.delete", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
         "Deletes a world and its backup for good: ask the player first. Not the one that is played.", kId,
         with_id<delete_save>},
        {"saves.restore", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
         "Brings back the world as it was when it was opened last; what it is now becomes the backup, so "
         "doing "
         "it twice changes nothing. Not the one that is played.",
         kId, with_id<restore_save>},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
