// Actions, keys and modes of the game: input.*, mode.*; resource.reload (ADR-058).
#include "app/engine.h"
#include "command/commands.h"
#include "command/params.h"
#include "core/strings.h"

#include <cmath>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

using params::check_keys;

void write_keys(JsonWriter& out, const char* key, const std::vector<platform::Button>& keys) {
    out.key(key);
    out.begin_array();
    for (const platform::Button b : keys) {
        out.string(platform::button_name(b));
    }
    out.end_array();
}

InputAction* find_action(VfEngine& e, yyjson_val* p, std::string* error) {
    std::string_view name;
    if (!params::get_str(p, "action", &name, error, true)) {
        return nullptr;
    }
    InputAction* a = e.input.find(name);
    if (!a) {
        *error = std::format("no action '{}' (see input.list)", name);
    }
    return a;
}

// Both can be heard at the same time.
bool meet(const InputAction& a, const InputAction& b) {
    if (a.modes.empty() || b.modes.empty()) {
        return true;
    }
    for (const std::string& m : a.modes) {
        if (std::find(b.modes.begin(), b.modes.end(), m) != b.modes.end()) {
            return true;
        }
    }
    return false;
}

void write_shared(JsonWriter& out, const VfEngine& e, const InputAction& a) {
    out.key("shares_keys_with");
    out.begin_array();
    for (const InputAction& b : e.input.actions()) {
        const bool same = std::any_of(a.keys.begin(), a.keys.end(), [&](platform::Button k) {
            return std::find(b.keys.begin(), b.keys.end(), k) != b.keys.end();
        });
        if (&a != &b && same && meet(a, b)) {
            out.string(b.name);
        }
    }
    out.end_array();
}

VfResult input_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    out.begin_array();
    for (const InputAction& a : e.input.actions()) {
        out.begin_object();
        out.key("name");
        out.string(a.name);
        out.key("doc");
        out.string(a.doc);
        out.key("kind");
        out.string(a.kind == VF_ACTION_MOTION ? "motion" : "button");
        write_keys(out, "keys", a.keys);
        write_keys(out, "defaults", a.defaults);
        write_shared(out, e, a);
        out.key("modes");
        out.begin_array();
        for (const std::string& m : a.modes) {
            out.string(m);
        }
        out.end_array();
        out.key("heard");
        out.boolean(e.input.heard(a));
        out.key("down");
        out.boolean((a.flags & VF_ACTION_DOWN) != 0);
        if (!a.command.empty()) {
            out.key("command");
            out.string(a.command);
        }
        out.end_object();
    }
    out.end_array();
    return VF_OK;
}

VfResult input_action(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"action", "hold", "motion"}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    InputAction* a = find_action(e, p, error);
    if (!a) {
        return VF_ERR_NOT_FOUND;
    }
    yyjson_val* motion = params::get(p, "motion");
    bool hold = false;
    const bool has_hold = params::get(p, "hold") != nullptr;
    if (!params::get_bool(p, "hold", false, &hold, error)) {
        return VF_ERR_INVALID_ARG;
    }
    if ((motion != nullptr) != (a->kind == VF_ACTION_MOTION) || (motion && has_hold)) {
        *error = a->kind == VF_ACTION_MOTION ? "a motion needs 'motion': [right, down] in pixels"
                                             : "'motion' is only for motions; a button is tapped or held";
        return VF_ERR_INVALID_ARG;
    }
    const bool letting_go = has_hold && !hold;
    if (!letting_go && !e.input.heard(*a)) {
        *error = std::format("'{}' is not heard in {}", a->name,
                             e.input.stack().empty() ? std::string("no mode")
                                                     : std::format("mode '{}'", e.input.stack().back()));
        return VF_ERR_WRONG_PHASE;
    }
    if (motion) {
        f64 v[2] = {};
        bool ok = yyjson_is_arr(motion) && yyjson_arr_size(motion) == 2;
        for (usize i = 0; ok && i < 2; ++i) {
            yyjson_val* n = yyjson_arr_get(motion, i);
            ok = yyjson_is_num(n) && std::abs(yyjson_get_num(n)) <= 1e6;
            v[i] = ok ? yyjson_get_num(n) : 0;
        }
        if (!ok) {
            *error = "'motion' must be [right, down] in pixels";
            return VF_ERR_INVALID_ARG;
        }
        a->x += static_cast<f32>(v[0]);
        a->y += static_cast<f32>(v[1]);
    } else {
        const bool was = a->fed_down;
        a->fed_down = has_hold && hold;
        if (!letting_go && !was) {
            const usize index = static_cast<usize>(a - e.input.actions().data());
            press_action(e, index, std::string(e.command_source));
        }
    }
    out.begin_object();
    out.key("ok");
    out.boolean(true);
    out.end_object();
    return VF_OK;
}

VfResult input_bind(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"action", "keys"}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    InputAction* a = find_action(e, p, error);
    if (!a) {
        return VF_ERR_NOT_FOUND;
    }
    std::vector<platform::Button> keys = a->defaults;
    if (yyjson_val* list = params::get(p, "keys")) {
        if (!yyjson_is_arr(list) || yyjson_arr_size(list) > InputRuntime::kMaxKeys) {
            *error = "'keys' must be an array of up to 8 names";
            return VF_ERR_INVALID_ARG;
        }
        keys.clear();
        size_t i, n;
        yyjson_val* v;
        yyjson_arr_foreach(list, i, n, v) {
            const std::string_view name = yyjson_is_str(v) ? yyjson_get_str(v) : "";
            const platform::Button b = platform::button_from_name(name);
            if (b == 0 || (b == platform::kButtonMouseMove) != (a->kind == VF_ACTION_MOTION)) {
                *error = std::format("key '{}' is unknown or does not fit (W, Space, Shift, Ctrl, Alt, F1, "
                                     "MouseLeft, MouseRight, MouseMiddle, WheelUp, WheelDown; MouseMove for "
                                     "motions)",
                                     name);
                return VF_ERR_INVALID_ARG;
            }
            keys.push_back(b);
        }
    }
    a->keys = std::move(keys);
    std::string path;
    const bool saved = e.window && !e.editor; // headless runs do not touch the player's settings
    if (saved && !save_player_keys(e, &path, error)) {
        return VF_ERR_UNKNOWN;
    }
    out.begin_object();
    write_keys(out, "keys", a->keys);
    write_shared(out, e, *a);
    out.key("saved");
    if (saved) {
        out.string(path);
    } else {
        out.boolean(false);
    }
    out.end_object();
    return VF_OK;
}

void write_modes(const VfEngine& e, JsonWriter& out) {
    out.begin_object();
    out.key("stack");
    out.begin_array();
    for (const std::string& s : e.input.stack()) {
        out.string(s);
    }
    out.end_array();
    out.key("paused");
    out.boolean(e.input.paused());
    out.key("captures_mouse");
    out.boolean(e.input.captures_mouse());
    out.key("modes");
    out.begin_array();
    for (const GameMode& m : e.input.modes()) {
        out.begin_object();
        out.key("name");
        out.string(m.name);
        out.key("doc");
        out.string(m.doc);
        out.key("captures_mouse");
        out.boolean((m.flags & VF_MODE_CAPTURE_MOUSE) != 0);
        out.key("pauses");
        out.boolean((m.flags & VF_MODE_PAUSE) != 0);
        out.end_object();
    }
    out.end_array();
    out.end_object();
}

VfResult mode_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    write_modes(e, out);
    return VF_OK;
}

VfResult mode_push(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view name;
    if (!check_keys(p, {"mode"}, error) || !params::get_str(p, "mode", &name, error, true)) {
        return VF_ERR_INVALID_ARG;
    }
    if (!e.input.find_mode(name)) {
        *error = std::format("no mode '{}' (see mode.list)", name);
        return VF_ERR_NOT_FOUND;
    }
    if (e.input.in_stack(name)) {
        *error = std::format("mode '{}' is already in the stack", name);
        return VF_ERR_ALREADY_EXISTS;
    }
    e.input.push(name);
    write_modes(e, out);
    return VF_OK;
}

VfResult mode_pop(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    if (e.input.stack().empty()) {
        *error = "the stack of modes is empty";
        return VF_ERR_NOT_FOUND;
    }
    e.input.pop();
    write_modes(e, out);
    return VF_OK;
}

VfResult mode_switch(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view name;
    if (!check_keys(p, {"mode"}, error) || !params::get_str(p, "mode", &name, error, true)) {
        return VF_ERR_INVALID_ARG;
    }
    if (!name.empty() && !e.input.find_mode(name)) {
        *error = std::format("no mode '{}' (see mode.list)", name);
        return VF_ERR_NOT_FOUND;
    }
    const std::string mode(name);
    e.input.clear_stack();
    if (!mode.empty()) {
        e.input.push(mode);
    }
    write_modes(e, out);
    return VF_OK;
}

void write_kinds(VfEngine& e, JsonWriter& out) {
    out.key("content");
    out.begin_object();
    for (const ContentTable& t : e.content.all()) {
        out.key(t.kind);
        out.u64(t.names.size());
    }
    out.end_object();
}

VfResult resource_reload(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    std::vector<std::string> names;
    // The tables first: they change nothing if a file is wrong.
    if (!load_content_tables(e, error) || !load_content_resources(e, error, &names)) {
        return VF_ERR_VALIDATION;
    }
    out.begin_object();
    out.key("resources");
    out.begin_array();
    for (const std::string& n : names) {
        out.string(n);
    }
    out.end_array();
    write_kinds(e, out);
    out.end_object();
    return VF_OK;
}

VfResult content_list(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {"kind"}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    std::string_view kind;
    if (!yyjson_obj_get(p, "kind")) {
        out.begin_object();
        write_kinds(e, out);
        out.end_object();
        return VF_OK;
    }
    if (!params::get_str(p, "kind", &kind, error, true)) {
        return VF_ERR_INVALID_ARG;
    }
    const ContentTable* t = e.content.find(kind);
    if (!t) {
        *error = std::format("the game has no content '{}', see content.list without arguments", kind);
        return VF_ERR_NOT_FOUND;
    }
    out.begin_object();
    out.key("kind");
    out.string(t->kind);
    out.key("names");
    out.begin_array();
    for (const VfStringId n : t->names) {
        out.string(strings::get(n));
    }
    out.end_array();
    out.key("row");
    reflect::write_json_schema(t->type, out);
    out.end_object();
    return VF_OK;
}

VfResult content_get(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view kind, name;
    if (!check_keys(p, {"kind", "name"}, error) || !params::get_str(p, "kind", &kind, error, true) ||
        !params::get_str(p, "name", &name, error, true)) {
        return VF_ERR_INVALID_ARG;
    }
    const ContentTable* t = e.content.find(kind);
    for (usize i = 0; t && i < t->names.size(); ++i) {
        if (strings::get(t->names[i]) == name) {
            out.begin_object();
            out.key("name");
            out.string(name);
            out.key("value");
            reflect::encode_json(t->type, t->row(i), out);
            out.end_object();
            return VF_OK;
        }
    }
    *error = std::format("no '{}' in '{}', see content.list", name, kind);
    return VF_ERR_NOT_FOUND;
}

constexpr const char* kNoParams = R"({"type":"object","properties":{},"additionalProperties":false})";
constexpr const char* kMode =
    R"({"type":"object","properties":{"mode":{"type":"string","description":"mygame:play, see mode.list"}},"required":["mode"],"additionalProperties":false})";

} // namespace

void register_input_commands(VfEngine& e) {
    const NativeCommandDesc list[] = {
        {"content.list", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Tables of the game that content packs fill (<pack>/<kind>/*.toml): the kinds and how many rows "
         "each has; "
         "with kind the names of its rows and the schema of a row.",
         R"({"type":"object","properties":{"kind":{"type":"string","description":"items"}},"additionalProperties":false})",
         content_list},
        {"content.get", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "One row of a table of the game, with defaults.",
         R"({"type":"object","properties":{"kind":{"type":"string","description":"items"},"name":{"type":"string","description":"pack:name, see content.list"}},"required":["kind","name"],"additionalProperties":false})",
         content_get},
        {"input.list", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Actions of the game: keys, modes they are heard in, whether they are down now.", kNoParams,
         input_list},
        {"input.action", CmdKind::Command, VF_CMD_FLAG_AI_EXPOSED,
         "Does what a key would do, without a keyboard: taps a button action, holds it (hold true, later "
         "false) or moves a motion. The game sees it in the next tick. An error if the mode on top does not "
         "hear the action.",
         R"({"type":"object","properties":{"action":{"type":"string","description":"mygame:jump, see input.list"},"hold":{"type":"boolean","description":"true: down until hold=false; left out: a tap"},"motion":{"type":"array","items":{"type":"number"},"minItems":2,"maxItems":2,"description":"[right, down] in pixels, for motions"}},"required":["action"],"additionalProperties":false})",
         input_action},
        {"input.bind", CmdKind::Control, VF_CMD_FLAG_AI_EXPOSED,
         "Changes the keys of an action; without keys back to the defaults. In a window the choice is saved "
         "for the player; headless it lasts until the end.",
         R"({"type":"object","properties":{"action":{"type":"string"},"keys":{"type":"array","items":{"type":"string"},"maxItems":8,"description":"W, Space, Shift, MouseLeft, WheelUp...; [] = no key"}},"required":["action"],"additionalProperties":false})",
         input_bind},
        {"mode.list", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "Modes of the game and the stack of them, bottom first: the one on top hears the actions.",
         kNoParams, mode_list},
        {"mode.push", CmdKind::Command, VF_CMD_FLAG_AI_EXPOSED,
         "Puts a mode on top: an inventory or a pause over the game.", kMode, mode_push},
        {"mode.pop", CmdKind::Command, VF_CMD_FLAG_AI_EXPOSED, "Takes the mode on top away.", kNoParams,
         mode_pop},
        {"mode.switch", CmdKind::Command, VF_CMD_FLAG_AI_EXPOSED,
         "Replaces the whole stack by one mode; an empty name: no mode, the window is a viewer.", kMode,
         mode_switch},
        {"resource.reload", CmdKind::Command, VF_CMD_FLAG_AI_EXPOSED,
         "Reads resources/*.toml and the tables of the game (content.list) again: tune numbers of the game "
         "while it runs. All or "
         "nothing; fields that the files do not name keep their values.",
         kNoParams, resource_reload},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
