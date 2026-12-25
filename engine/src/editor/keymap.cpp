#include "editor/keymap.h"

#include <format>
#include <toml++/toml.hpp>

namespace vf::editor {
namespace {

using platform::Key;
using platform::kModAlt;
using platform::kModCtrl;
using platform::kModShift;

constexpr KeyBinding k(Key key, u8 mods = 0) {
    return {key, mods};
}
constexpr KeyBinding kNone{};

constexpr ActionContext G = ActionContext::Global;
constexpr ActionContext E = ActionContext::Edit;
constexpr ActionContext O = ActionContext::Object;
constexpr ActionContext B = ActionContext::Both;
constexpr ActionContext P = ActionContext::Pose;
constexpr ActionContext T = ActionContext::Stand;
constexpr ActionContext X = ActionContext::Boxes;
constexpr ActionContext L = ActionContext::Plan;
constexpr ActionContext W = ActionContext::Wiki;
constexpr ActionContext D = ActionContext::Board;
constexpr ActionContext A = ActionContext::Stages;

// Indexed by Action. Defaults follow Blender where it has the action, pixel editors for the tools
// (ADR-035), and ADR-036 for Object mode.
constexpr ActionInfo kActions[] = {
    {"", "", G, "", {kNone, kNone}},
    {"file.new", "New Model", G, "model.new", {k(Key::N, kModCtrl), kNone}},
    {"file.open", "Open...", G, "model.open", {k(Key::O, kModCtrl), kNone}},
    {"file.save", "Save", G, "model.save", {k(Key::S, kModCtrl), kNone}},
    {"file.save_as", "Save As...", G, "model.save", {k(Key::S, kModCtrl | kModShift), kNone}},
    {"file.save_incremental", "Save New Version", G, "model.save", {k(Key::S, kModCtrl | kModAlt), kNone}},
    {"file.close", "Close", G, "model.close", {k(Key::W, kModCtrl), kNone}},
    {"app.quit", "Quit", G, "", {k(Key::Q, kModCtrl), kNone}},
    {"edit.undo", "Undo", G, "model.undo", {k(Key::Z, kModCtrl), kNone}},
    {"edit.redo", "Redo", G, "model.redo", {k(Key::Z, kModCtrl | kModShift), k(Key::Y, kModCtrl)}},
    {"edit.search", "Search Commands...", G, "cmd.list", {k(Key::F3), kNone}},
    {"edit.repeat", "Repeat Last", G, "", {k(Key::R, kModShift), kNone}},
    {"view.toggle_mode", "Switch Edit / Object Mode", G, "", {k(Key::Tab), kNone}},
    {"view.xray", "X-Ray", G, "view.options", {k(Key::Z, kModAlt), kNone}},
    {"view.shading", "Next Shading", G, "view.options", {k(Key::Z, kModShift), kNone}},
    {"view.pose_mode", "Pose Mode", G, "view.timeline", {k(Key::Tab, kModCtrl), kNone}},
    {"view.local", "Local View", G, "view.options", {k(Key::Slash), kNone}},
    {"view.plan", "Project Plan", G, "plan.show", {k(Key::P, kModCtrl), kNone}},
    {"view.wiki", "Encyclopedia", G, "wiki.show", {k(Key::E, kModCtrl), kNone}},
    {"view.board", "Content Board", G, "board.show", {k(Key::B, kModCtrl), kNone}},
    {"view.stages", "Stages of the Game", G, "stages.show", {k(Key::T, kModCtrl), kNone}},

    {"tool.pencil", "Pencil", E, "model.brush", {k(Key::B), kNone}},
    {"tool.eraser", "Eraser", E, "model.brush", {k(Key::E), kNone}},
    {"tool.paint", "Paint", E, "model.brush", {k(Key::V), kNone}},
    {"tool.fill", "Fill", E, "model.flood_fill", {k(Key::K), kNone}},
    {"tool.eyedropper", "Eyedropper", E, "", {k(Key::I), kNone}},
    {"tool.sculpt", "Sculpt", E, "model.sculpt", {k(Key::S), kNone}},
    {"tool.select_box", "Box select", E, "model.select", {k(Key::M), kNone}},
    {"tool.select_lasso", "Lasso select", E, "model.select", {k(Key::Q), kNone}},
    {"tool.select_wand", "Wand", E, "model.select", {k(Key::W), kNone}},
    {"tool.select_face", "Face select", E, "model.select", {k(Key::F), kNone}},
    {"tool.ruler", "Ruler", E, "", {k(Key::U), kNone}},
    {"brush.smaller", "Smaller Brush", E, "", {k(Key::LeftBracket), kNone}},
    {"brush.bigger", "Bigger Brush", E, "", {k(Key::RightBracket), kNone}},
    {"brush.symmetry_x", "Symmetry X", E, "", {k(Key::X, kModShift), kNone}},
    {"brush.symmetry_y", "Symmetry Y", E, "", {kNone, kNone}},
    {"brush.symmetry_z", "Symmetry Z", E, "", {kNone, kNone}},

    {"select.all", "Select All", E, "model.select", {k(Key::A), kNone}},
    {"select.none", "Select None", E, "model.select", {k(Key::A, kModAlt), kNone}},
    {"select.invert", "Invert Selection", E, "model.select", {k(Key::I, kModCtrl), kNone}},
    {"select.grow",
     "Grow Selection",
     E,
     "model.select",
     {k(Key::Equals, kModCtrl), k(Key::KpPlus, kModCtrl)}},
    {"select.shrink",
     "Shrink Selection",
     E,
     "model.select",
     {k(Key::Minus, kModCtrl), k(Key::KpMinus, kModCtrl)}},
    {"selection.delete", "Delete Selected Voxels", E, "model.selection.delete", {k(Key::X), k(Key::Delete)}},
    {"selection.extrude", "Extrude", E, "model.transform_selection", {k(Key::E, kModAlt), kNone}},
    {"selection.separate", "Separate to New Part", E, "model.part.separate", {k(Key::P), kNone}},
    {"edit.copy", "Copy", E, "model.copy", {k(Key::C, kModCtrl), kNone}},
    {"edit.paste", "Paste", E, "model.paste", {k(Key::V, kModCtrl), kNone}},
    {"edit.add_shape", "Add Shape", E, "model.primitive", {k(Key::A, kModShift), kNone}},
    {"view.last_operation", "Last Operation Panel", E, "", {k(Key::F9), kNone}},

    {"transform.move", "Move", B, "model.part.set", {k(Key::G), kNone}},
    {"transform.rotate", "Rotate", B, "model.part.transform", {k(Key::R), kNone}},

    {"transform.scale", "Scale", O, "model.part.transform", {k(Key::S), kNone}},
    {"object.duplicate", "Duplicate", O, "model.part.duplicate", {k(Key::D, kModShift), kNone}},
    {"object.join", "Join", O, "model.part.join", {k(Key::J, kModCtrl), kNone}},
    {"object.hide", "Hide", O, "model.part.set", {k(Key::H), kNone}},
    {"object.hide_others", "Hide Others", O, "model.part.set", {k(Key::H, kModShift), kNone}},
    {"object.show_all", "Show all", O, "model.part.set", {k(Key::H, kModAlt), kNone}},
    {"object.delete", "Delete Parts", O, "model.part.remove", {k(Key::X), k(Key::Delete)}},
    {"object.select_all", "Select All Parts", O, "", {k(Key::A), kNone}},
    {"object.select_none", "Select No Parts", O, "", {k(Key::A, kModAlt), kNone}},

    {"pose.scale", "Scale Bones", P, "model.pose.set", {k(Key::S), kNone}},
    {"pose.add_bone", "Add Bone", P, "model.bone.add", {k(Key::A, kModShift), kNone}},
    {"pose.delete", "Delete Bones or Keys", P, "model.bone.remove", {k(Key::X), k(Key::Delete)}},
    {"pose.select_all", "Select All Bones", P, "", {k(Key::A), kNone}},
    {"pose.select_none", "Select No Bones", P, "", {k(Key::A, kModAlt), kNone}},
    {"pose.insert_key", "Insert Key", P, "model.key.set", {k(Key::I), kNone}},
    {"pose.reset", "Reset Pose", P, "model.pose.reset", {k(Key::R, kModAlt), kNone}},
    {"pose.mirror", "Mirror Pose", P, "model.pose.mirror", {k(Key::M, kModCtrl), kNone}},
    {"pose.play", "Play / Stop", P, "view.timeline", {k(Key::Space), kNone}},
    {"pose.next_frame", "Next Frame", P, "view.timeline", {k(Key::Right), kNone}},
    {"pose.previous_frame", "Previous Frame", P, "view.timeline", {k(Key::Left), kNone}},
    {"pose.next_key", "Next Key", P, "view.timeline", {k(Key::Up), kNone}},
    {"pose.previous_key", "Previous Key", P, "view.timeline", {k(Key::Down), kNone}},
    {"stand.place", "Place Blocks", T, "bench.place", {k(Key::B), kNone}},
    {"stand.erase", "Erase Blocks", T, "bench.place", {k(Key::E), kNone}},
    {"stand.pick", "Pick a Block", T, "", {k(Key::I), kNone}},
    {"stand.use", "Use Blocks", T, "bench.interact", {k(Key::U), kNone}},
    {"stand.rotate", "Turn the Block", T, "", {k(Key::R), kNone}},
    {"stand.next_state", "Next State", T, "", {k(Key::T), kNone}},
    {"stand.layout", "Lay Out the Stand", T, "bench.layout", {k(Key::L), kNone}},
    {"stand.check", "Check the Stand", T, "bench.check", {k(Key::C), kNone}},
    {"box.edit", "Edit Boxes", X, "box.set", {k(Key::V), kNone}},
    {"box.paint", "Paint Pixels", X, "box.texture.paint", {k(Key::B), kNone}},
    {"box.fill", "Fill Area", X, "box.texture.paint", {k(Key::K), kNone}},
    {"box.pick", "Pick Colour", X, "", {k(Key::I), kNone}},
    {"box.add", "Add Box", X, "box.add", {k(Key::A, kModShift), kNone}},
    {"box.duplicate", "Duplicate Box", X, "box.add", {k(Key::D, kModShift), kNone}},
    {"box.delete", "Delete Box", X, "box.remove", {k(Key::X), k(Key::Delete)}},
    {"plan.add", "Add Card", L, "plan.set", {k(Key::A, kModShift), k(Key::N)}},
    {"plan.delete", "Delete Card", L, "plan.remove", {k(Key::Delete), k(Key::X)}},
    {"plan.fit", "Show All", L, "", {k(Key::Home), kNone}},
    {"wiki.add", "Add Entry", W, "wiki.set", {k(Key::A, kModShift), k(Key::N)}},
    {"wiki.delete", "Delete Entry", W, "wiki.remove", {k(Key::Delete), kNone}},
    {"wiki.find", "Search", W, "wiki.find", {k(Key::F, kModCtrl), kNone}},
    {"wiki.back", "Back", W, "", {k(Key::Left, kModAlt), kNone}},
    {"wiki.forward", "Forward", W, "", {k(Key::Right, kModAlt), kNone}},
    {"board.add", "Add Card", D, "board.set", {k(Key::A, kModShift), k(Key::N)}},
    {"board.delete", "Delete Card", D, "board.remove", {k(Key::Delete), k(Key::X)}},
    {"board.fit", "Show All", D, "", {k(Key::Home), kNone}},
    {"stages.add", "Add Stage", A, "stages.set", {k(Key::A, kModShift), k(Key::N)}},
};
static_assert(std::size(kActions) == kActionCount, "one entry per Action");

// Short key labels for menus and tooltips (the file keeps the full names).
const char* key_label(Key key) {
    switch (key) {
    case Key::LeftBracket:
        return "[";
    case Key::RightBracket:
        return "]";
    case Key::Equals:
        return "=";
    case Key::Minus:
        return "-";
    case Key::KpPlus:
        return "Numpad+";
    case Key::KpMinus:
        return "Numpad-";
    case Key::Grave:
        return "`";
    case Key::Slash:
        return "/";
    case Key::Backslash:
        return "\\";
    case Key::Period:
        return ".";
    case Key::Comma:
        return ",";
    case Key::Semicolon:
        return ";";
    default:
        return platform::key_name(key);
    }
}

bool iequals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (usize i = 0; i < a.size(); ++i) {
        const auto lo = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
        if (lo(a[i]) != lo(b[i])) {
            return false;
        }
    }
    return true;
}

std::string toml_string(std::string_view s) {
    std::string out = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out + "\"";
}

} // namespace

std::string binding_name(KeyBinding b) {
    if (!b.bound()) {
        return {};
    }
    std::string out;
    if (b.mods & kModCtrl) {
        out += "Ctrl+";
    }
    if (b.mods & kModShift) {
        out += "Shift+";
    }
    if (b.mods & kModAlt) {
        out += "Alt+";
    }
    return out + platform::key_name(b.key);
}

bool binding_from_name(std::string_view text, KeyBinding* out) {
    *out = {};
    if (text.empty()) {
        return true;
    }
    u8 mods = 0;
    while (true) {
        const usize plus = text.find('+');
        if (plus == std::string_view::npos || plus + 1 == text.size()) {
            break; // the rest is the key ("NumpadPlus" has no '+'; a trailing '+' is not a key)
        }
        const std::string_view m = text.substr(0, plus);
        if (iequals(m, "ctrl") || iequals(m, "control")) {
            mods |= kModCtrl;
        } else if (iequals(m, "shift")) {
            mods |= kModShift;
        } else if (iequals(m, "alt")) {
            mods |= kModAlt;
        } else {
            return false;
        }
        text.remove_prefix(plus + 1);
    }
    const Key key = platform::key_from_name(text);
    if (key == Key::None) {
        return false;
    }
    *out = {key, mods};
    return true;
}

const ActionInfo& action_info(Action a) {
    const u32 i = static_cast<u32>(a);
    return kActions[i < kActionCount ? i : 0];
}

Action action_from_id(std::string_view id) {
    for (u32 i = 1; i < kActionCount; ++i) {
        if (id == kActions[i].id) {
            return static_cast<Action>(i);
        }
    }
    return Action::None;
}

bool contexts_overlap(ActionContext a, ActionContext b) {
    if (a == ActionContext::Global || b == ActionContext::Global || a == b) {
        return true;
    }
    const auto alone = [](ActionContext c) {
        return c == ActionContext::Stand || c == ActionContext::Boxes || c == ActionContext::Plan ||
               c == ActionContext::Wiki || c == ActionContext::Board || c == ActionContext::Stages;
    };
    if (alone(a) || alone(b)) {
        return false;
    }
    return a == ActionContext::Both || b == ActionContext::Both;
}

void Keymap::reset() {
    for (u32 i = 0; i < kActionCount; ++i) {
        reset(static_cast<Action>(i));
    }
}

void Keymap::reset(Action a) {
    const u32 i = static_cast<u32>(a);
    for (u32 s = 0; s < kBindingSlots; ++s) {
        m_keys[i][s] = kActions[i].defaults[s];
    }
}

bool Keymap::is_default(Action a) const {
    const u32 i = static_cast<u32>(a);
    for (u32 s = 0; s < kBindingSlots; ++s) {
        if (!(m_keys[i][s] == kActions[i].defaults[s])) {
            return false;
        }
    }
    return true;
}

Action Keymap::find(KeyBinding b, bool object_mode, bool pose_mode) const {
    return find(b, pose_mode     ? ActionContext::Pose
                   : object_mode ? ActionContext::Object
                                 : ActionContext::Edit);
}

Action Keymap::find(KeyBinding b, ActionContext mode) const {
    if (!b.bound()) {
        return Action::None;
    }
    for (u32 i = 1; i < kActionCount; ++i) {
        if (!contexts_overlap(kActions[i].context, mode)) {
            continue;
        }
        for (u32 s = 0; s < kBindingSlots; ++s) {
            if (m_keys[i][s] == b) {
                return static_cast<Action>(i);
            }
        }
    }
    return Action::None;
}

Action Keymap::conflict(Action a, u32 slot) const {
    const u32 ai = static_cast<u32>(a);
    const KeyBinding b = m_keys[ai][slot];
    if (!b.bound()) {
        return Action::None;
    }
    for (u32 i = 1; i < kActionCount; ++i) {
        if (!contexts_overlap(kActions[i].context, kActions[ai].context)) {
            continue;
        }
        for (u32 s = 0; s < kBindingSlots; ++s) {
            if ((i != ai || s != slot) && m_keys[i][s] == b) {
                return static_cast<Action>(i);
            }
        }
    }
    return Action::None;
}

std::string binding_label(KeyBinding b) {
    if (!b.bound()) {
        return {};
    }
    std::string out;
    if (b.mods & kModCtrl) {
        out += "Ctrl+";
    }
    if (b.mods & kModShift) {
        out += "Shift+";
    }
    if (b.mods & kModAlt) {
        out += "Alt+";
    }
    return out + key_label(b.key);
}

std::string Keymap::hint(Action a) const {
    for (u32 s = 0; s < kBindingSlots; ++s) {
        if (get(a, s).bound()) {
            return binding_label(get(a, s));
        }
    }
    return {};
}

std::string Keymap::to_toml() const {
    std::string out = "# VoxForge editor keymap: only the actions whose keys differ from the defaults.\n"
                      "# Names of actions and keys: Settings > Keys. [] leaves an action without a key.\n"
                      "format = \"vfkeymap\"\nversion = 1\n\n[keys]\n";
    for (u32 i = 1; i < kActionCount; ++i) {
        const Action a = static_cast<Action>(i);
        if (is_default(a)) {
            continue;
        }
        out += toml_string(kActions[i].id) + " = [";
        bool first = true;
        for (u32 s = 0; s < kBindingSlots; ++s) {
            if (m_keys[i][s].bound()) {
                out += (first ? "" : ", ") + toml_string(binding_name(m_keys[i][s]));
                first = false;
            }
        }
        out += "]\n";
    }
    return out;
}

bool Keymap::load_toml(std::string_view text, std::string_view source, std::vector<std::string>* warnings) {
    reset();
    toml::parse_result parsed = toml::parse(text, source);
    if (!parsed) {
        const toml::parse_error& err = parsed.error();
        warnings->push_back(std::format("{}:{}: {}", source, err.source().begin.line, err.description()));
        return false;
    }
    const toml::table& root = parsed.table();
    if (root["format"].value_or(std::string_view{}) != "vfkeymap") {
        warnings->push_back(std::format("{}: not a keymap (format = \"vfkeymap\" expected)", source));
        return false;
    }
    const toml::table* keys = root["keys"].as_table();
    if (!keys) {
        return true;
    }
    for (const auto& [name, value] : *keys) {
        const Action a = action_from_id(name.str());
        if (a == Action::None) {
            warnings->push_back(std::format("{}: unknown action '{}'", source, name.str()));
            continue;
        }
        KeyBinding slots[kBindingSlots] = {};
        u32 count = 0;
        bool ok = true;
        auto add = [&](const toml::node& n) {
            const std::optional<std::string_view> s = n.value<std::string_view>();
            KeyBinding b;
            if (!s || !binding_from_name(*s, &b)) {
                warnings->push_back(std::format("{}: action '{}': bad key '{}'", source, name.str(),
                                                s ? *s : std::string_view("?")));
                ok = false;
                return;
            }
            if (b.bound() && count < kBindingSlots) {
                slots[count++] = b;
            }
        };
        if (const toml::array* arr = value.as_array()) {
            for (const toml::node& n : *arr) {
                add(n);
            }
            if (arr->size() > kBindingSlots) {
                warnings->push_back(std::format("{}: action '{}': at most {} keys, the rest are ignored",
                                                source, name.str(), kBindingSlots));
            }
        } else {
            add(value);
        }
        if (!ok) {
            continue; // keep the default rather than half of the user's keys
        }
        for (u32 s = 0; s < kBindingSlots; ++s) {
            set(a, s, slots[s]);
        }
    }
    return true;
}

} // namespace vf::editor
