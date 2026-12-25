// The screens of the game for those without eyes and a mouse: ui.* (ADR-064).
#include "app/engine.h"
#include "command/commands.h"
#include "command/params.h"

#include <cmath>
#include <format>
#include <yyjson.h>

namespace vf {
namespace {

using params::check_keys;

bool ready(VfEngine& e, std::string* error) {
    if (!e.ui.ui) {
        *error = "the game has no screens: <pack>/ui/screens.toml";
        return false;
    }
    update_game_ui(e, e.ui.width, e.ui.height);
    return true;
}

VfResult ui_read(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view id;
    if (!check_keys(p, {"id"}, error) || !params::get_str(p, "id", &id, error, false)) {
        return VF_ERR_INVALID_ARG;
    }
    if (!ready(e, error)) {
        return VF_ERR_NOT_FOUND;
    }
    out.begin_object();
    out.key("size");
    out.begin_array();
    out.u64(e.ui.width);
    out.u64(e.ui.height);
    out.end_array();
    out.key("items");
    out.begin_array();
    for (const ui::UiItem& i : e.ui.ui->items()) {
        if (!id.empty() && i.id != id) {
            continue;
        }
        out.begin_object();
        out.key("screen");
        out.string(i.screen);
        if (!i.id.empty()) {
            out.key("id");
            out.string(i.id);
        }
        if (!i.classes.empty()) {
            out.key("class");
            out.string(i.classes);
        }
        if (!i.text.empty()) {
            out.key("text");
            out.string(i.text);
        }
        if (i.field) {
            out.key("field");
            out.boolean(true);
        }
        out.key("rect");
        out.begin_array();
        for (const f32 v : {i.x, i.y, i.w, i.h}) {
            out.i64(std::lround(v));
        }
        out.end_array();
        out.end_object();
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult act(VfEngine& e, bool ok, JsonWriter& out, std::string* error) {
    if (!ok) {
        return VF_ERR_NOT_FOUND;
    }
    std::vector<std::string> errors;
    run_ui_commands(e, e.command_source.empty() ? "ui" : e.command_source, &errors);
    if (!errors.empty()) {
        *error = errors.front();
        return VF_ERR_VALIDATION;
    }
    out.begin_object();
    out.key("modes");
    out.begin_array();
    for (const std::string& m : e.input.stack()) {
        out.string(m);
    }
    out.end_array();
    out.end_object();
    return VF_OK;
}

VfResult ui_click(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view id, button = "left";
    bool shift = false;
    if (!check_keys(p, {"id", "button", "shift"}, error) || !params::get_str(p, "id", &id, error, true) ||
        !params::get_str(p, "button", &button, error, false) ||
        !params::get_bool(p, "shift", false, &shift, error)) {
        return VF_ERR_INVALID_ARG;
    }
    if (button != "left" && button != "right" && button != "middle") {
        *error = "'button' must be left, right or middle";
        return VF_ERR_INVALID_ARG;
    }
    if (!ready(e, error)) {
        return VF_ERR_NOT_FOUND;
    }
    return act(e,
               e.ui.ui->click(id,
                              button == "left"    ? 0
                              : button == "right" ? 1
                                                  : 2,
                              shift, error),
               out, error);
}

VfResult ui_hover(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view id;
    if (!check_keys(p, {"id"}, error) || !params::get_str(p, "id", &id, error, true)) {
        return VF_ERR_INVALID_ARG;
    }
    if (!ready(e, error)) {
        return VF_ERR_NOT_FOUND;
    }
    return act(e, e.ui.ui->hover(id, error), out, error);
}

VfResult ui_type(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    std::string_view id, text;
    bool enter = false;
    if (!check_keys(p, {"id", "text", "enter"}, error) || !params::get_str(p, "id", &id, error, true) ||
        !params::get_str(p, "text", &text, error, true) ||
        !params::get_bool(p, "enter", false, &enter, error)) {
        return VF_ERR_INVALID_ARG;
    }
    if (!ready(e, error)) {
        return VF_ERR_NOT_FOUND;
    }
    return act(e, e.ui.ui->type(id, text, enter, error), out, error);
}

VfResult ui_reload(VfEngine& e, yyjson_val* p, JsonWriter& out, std::string* error) {
    if (!check_keys(p, {}, error)) {
        return VF_ERR_INVALID_ARG;
    }
    if (!load_game_ui(e, error)) {
        return VF_ERR_VALIDATION;
    }
    out.begin_object();
    out.key("screens");
    out.u64(e.ui.screens.size());
    out.end_object();
    return VF_OK;
}

} // namespace

void register_ui_commands(VfEngine& e) {
    const NativeCommandDesc list[] = {
        {"ui.read", CmdKind::Query, VF_CMD_FLAG_AI_EXPOSED,
         "The screens of the game as text: what is visible now, each element with an id or a text, its place "
         "in "
         "pixels. Works without a window.",
         R"({"type":"object","properties":{"id":{"type":"string","description":"only this element"}},"additionalProperties":false})",
         ui_read},
        {"ui.click", CmdKind::Command, VF_CMD_FLAG_AI_EXPOSED,
         "Clicks in the middle of an element of a screen, as with the mouse, and runs what it asks for. An "
         "error "
         "if it is not visible or something lies over it.",
         R"({"type":"object","properties":{"id":{"type":"string","description":"see ui.read"},"button":{"type":"string","enum":["left","right","middle"]},"shift":{"type":"boolean"}},"required":["id"],"additionalProperties":false})",
         ui_click},
        {"ui.hover", CmdKind::Command, VF_CMD_FLAG_AI_EXPOSED,
         "Puts the mouse over an element of a screen: hints appear.",
         R"({"type":"object","properties":{"id":{"type":"string","description":"see ui.read"}},"required":["id"],"additionalProperties":false})",
         ui_hover},
        {"ui.type", CmdKind::Command, VF_CMD_FLAG_AI_EXPOSED,
         "Writes into a text field of a screen, instead of what stands there; enter: then presses Enter.",
         R"({"type":"object","properties":{"id":{"type":"string","description":"see ui.read: field = true"},"text":{"type":"string"},"enter":{"type":"boolean"}},"required":["id","text"],"additionalProperties":false})",
         ui_type},
        {"ui.reload", CmdKind::Command, VF_CMD_FLAG_AI_EXPOSED,
         "Reads <pack>/ui again: change how the screens look while the game runs.",
         R"({"type":"object","properties":{},"additionalProperties":false})", ui_reload},
    };
    for (const NativeCommandDesc& d : list) {
        e.commands.add_native(d);
    }
}

} // namespace vf
