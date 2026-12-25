#include "app/input.h"

#include "app/engine.h"
#include "command/commands.h"
#include "core/log.h"
#include "platform/platform.h"
#include "ui/i18n.h"

#include <algorithm>
#include <format>
#include <iterator>
#include <toml++/toml.hpp>
#include <utility>
#include <yyjson.h>

namespace vf {
namespace {

constexpr usize kMaxKeysFile = 1u << 20;

std::string_view view(VfStr s) {
    return s.ptr ? std::string_view(s.ptr, s.len) : std::string_view();
}

bool valid_name(std::string_view s) { // "namespace:snake_name"
    const usize colon = s.find(':');
    const auto word = [](std::string_view w) {
        return !w.empty() && std::all_of(w.begin(), w.end(), [](char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
        });
    };
    return colon != std::string_view::npos && word(s.substr(0, colon)) && word(s.substr(colon + 1));
}

bool fits(u32 kind, platform::Button b) {
    return platform::is_motion(b) == (kind == VF_ACTION_MOTION);
}

std::string keys_file(const VfEngine& e) {
    return platform::user_config_dir() + "games/" + e.game.name() + "/keys.toml";
}

} // namespace

void InputRuntime::begin_registration() {
    for (InputAction& a : m_actions) {
        a.declared = false;
    }
    for (GameMode& m : m_modes) {
        m.declared = false;
    }
}

void InputRuntime::end_registration() {
    std::erase_if(m_actions, [](const InputAction& a) { return !a.declared; });
    std::erase_if(m_modes, [](const GameMode& m) { return !m.declared; });
    std::erase_if(m_stack, [&](const std::string& s) { return !find_mode(s); });
    m_states.clear(); // they point into the names
    for (const InputAction& a : m_actions) {
        m_states.push_back({{a.name.data(), a.name.size()}, 0, 0, a.flags, 0});
    }
}

bool InputRuntime::define_mode(const VfModeDesc& d, std::string* error) {
    const std::string_view name = view(d.name);
    if (!valid_name(name)) {
        *error = std::format("mode name '{}' must look like 'namespace:snake_name'", name);
        return false;
    }
    if ((d.flags & ~(VF_MODE_CAPTURE_MOUSE | VF_MODE_PAUSE)) != 0) {
        *error = std::format("mode '{}': unknown flags {}", name, d.flags);
        return false;
    }
    auto it = std::find_if(m_modes.begin(), m_modes.end(), [&](const GameMode& m) { return m.name == name; });
    if (it != m_modes.end() && it->declared) {
        *error = std::format("mode '{}' is already defined", name);
        return false;
    }
    if (it == m_modes.end()) {
        if (m_modes.size() == kMaxModes) {
            *error = std::format("more than {} modes", kMaxModes);
            return false;
        }
        it = m_modes.insert(m_modes.end(), GameMode{});
    }
    *it = {std::string(name), std::string(view(d.doc)), d.flags, true};
    return true;
}

bool InputRuntime::add_action(const VfActionDesc& d, std::string* error) {
    const std::string_view name = view(d.name);
    const auto fail = [&](std::string text) {
        *error = std::format("action '{}': {}", name, text);
        return false;
    };
    if (!valid_name(name)) {
        return fail("the name must look like 'namespace:snake_name'");
    }
    if (d.kind != VF_ACTION_BUTTON && d.kind != VF_ACTION_MOTION) {
        return fail("unknown kind");
    }
    if ((d.key_count > 0 && !d.keys) || (d.mode_count > 0 && !d.modes) || d.key_count > kMaxKeys ||
        d.mode_count > kMaxModes) {
        return fail("keys or modes is NULL, or there are more than 8 keys");
    }
    InputAction a;
    a.name = name;
    a.doc = view(d.doc);
    a.kind = d.kind;
    a.command = view(d.command);
    a.command_args = view(d.command_args_json);
    a.declared = true;
    for (u32 i = 0; i < d.key_count; ++i) {
        const platform::Button b = platform::button_from_name(view(d.keys[i]));
        if (b == 0 || !fits(d.kind, b)) {
            return fail(std::format("key '{}' {}", view(d.keys[i]),
                                    b == 0 ? "is unknown"
                                           : "does not fit: MouseMove and PadLook are for motions only"));
        }
        a.defaults.push_back(b);
    }
    for (u32 i = 0; i < d.mode_count; ++i) {
        const GameMode* m = find_mode(view(d.modes[i]));
        if (!m || !m->declared) {
            return fail(std::format("unknown mode '{}' (define modes before actions)", view(d.modes[i])));
        }
        a.modes.push_back(m->name);
    }
    if (!a.command_args.empty()) {
        yyjson_doc* doc = yyjson_read(a.command_args.data(), a.command_args.size(), 0);
        const bool object = doc && yyjson_is_obj(yyjson_doc_get_root(doc));
        yyjson_doc_free(doc);
        if (!object) {
            return fail("command_args_json is not a JSON object");
        }
    }
    a.keys = a.defaults;
    if (InputAction* old = find(name)) {
        if (old->declared) {
            return fail("already registered");
        }
        if (old->kind == a.kind) { // hot reload
            a.keys = old->keys == old->defaults ? a.defaults : old->keys;
            a.key_down = old->key_down;
            a.fed_down = old->fed_down;
            a.tapped = old->tapped;
            a.flags = old->flags;
        }
        *old = std::move(a);
        return true;
    }
    if (m_actions.size() == kMaxActions) {
        return fail(std::format("more than {} actions", kMaxActions));
    }
    m_actions.push_back(std::move(a));
    return true;
}

InputAction* InputRuntime::find(std::string_view name) {
    const auto it = std::find_if(m_actions.begin(), m_actions.end(),
                                 [&](const InputAction& a) { return a.name == name; });
    return it == m_actions.end() ? nullptr : &*it;
}

const GameMode* InputRuntime::find_mode(std::string_view name) const {
    const auto it =
        std::find_if(m_modes.begin(), m_modes.end(), [&](const GameMode& m) { return m.name == name; });
    return it == m_modes.end() ? nullptr : &*it;
}

bool InputRuntime::heard(const InputAction& a) const {
    return a.modes.empty() ||
           (!m_stack.empty() && std::find(a.modes.begin(), a.modes.end(), m_stack.back()) != a.modes.end());
}

bool InputRuntime::in_stack(std::string_view mode) const {
    return std::find(m_stack.begin(), m_stack.end(), mode) != m_stack.end();
}

void InputRuntime::push(std::string_view mode) {
    m_stack.emplace_back(mode);
}

bool InputRuntime::any(u32 flag) const {
    return std::any_of(m_stack.begin(), m_stack.end(), [&](const std::string& s) {
        const GameMode* m = find_mode(s);
        return m && (m->flags & flag) != 0;
    });
}

bool InputRuntime::captures_mouse() const {
    const GameMode* m = m_stack.empty() ? nullptr : find_mode(m_stack.back());
    return m && (m->flags & VF_MODE_CAPTURE_MOUSE) != 0;
}

void InputRuntime::publish() {
    for (usize i = 0; i < m_states.size(); ++i) {
        InputAction& a = m_actions[i];
        const bool was = (a.flags & VF_ACTION_DOWN) != 0;
        // A tap shorter than a tick still lasts one tick. One made before a menu opened counts too.
        const bool down = a.tapped || (heard(a) && (a.key_down || a.fed_down));
        a.flags = (down ? VF_ACTION_DOWN : 0u) | (a.tapped ? VF_ACTION_PRESSED : 0u) |
                  (was && !down ? VF_ACTION_RELEASED : 0u);
        m_states[i].x = a.x;
        m_states[i].y = a.y;
        m_states[i].flags = a.flags;
        a.tapped = false;
        a.x = a.y = 0;
    }
}

void InputRuntime::set_state(usize i, u32 flags, f32 x, f32 y) {
    m_actions[i].flags = m_states[i].flags = flags;
    m_states[i].x = x;
    m_states[i].y = y;
}

std::string InputRuntime::to_toml() const {
    std::string out = "# Keys of the player: only the actions that differ from the defaults.\n"
                      "# [] leaves an action without a key.\nformat = \"vfkeys\"\nversion = 1\n\n[keys]\n";
    for (const InputAction& a : m_actions) {
        if (a.keys == a.defaults) {
            continue;
        }
        out += std::format("\"{}\" = [", a.name);
        for (usize i = 0; i < a.keys.size(); ++i) {
            out += std::format("{}\"{}\"", i == 0 ? "" : ", ", platform::button_name(a.keys[i]));
        }
        out += "]\n";
    }
    return out;
}

void InputRuntime::load_toml(std::string_view text, std::string_view source,
                             std::vector<std::string>* warnings) {
    const toml::parse_result parsed = toml::parse(text, source);
    if (!parsed) {
        warnings->push_back(std::format("{}:{}: {}", source, parsed.error().source().begin.line,
                                        parsed.error().description()));
        return;
    }
    const toml::table* keys = parsed.table()["keys"].as_table();
    if (!keys) {
        return;
    }
    for (const auto& [name, node] : *keys) {
        const auto warn = [&, line = node.source().begin.line](std::string what) {
            warnings->push_back(std::format("{}:{}: {}", source, line, what));
        };
        InputAction* a = find(name.str());
        const toml::array* list = node.as_array();
        if (!a || !list || list->size() > kMaxKeys) {
            warn(std::format("'{}' {}", name.str(), a ? "needs a list of up to 8 keys" : "is no action"));
            continue;
        }
        std::vector<platform::Button> found;
        for (const toml::node& n : *list) {
            const std::string key = n.value_or(std::string());
            const platform::Button b = platform::button_from_name(key);
            if (b == 0 || !fits(a->kind, b)) {
                warn(std::format("'{}': unknown key '{}'", name.str(), key));
            } else {
                found.push_back(b);
            }
        }
        if (found.size() == list->size()) {
            a->keys = std::move(found);
        }
    }
}

static void run_quiet(VfEngine& e, std::string_view source, const std::string command, const std::string args,
                      std::string_view of) { // copies: the command may reload the game
    yyjson_doc* doc = args.empty() ? nullptr : yyjson_read(args.data(), args.size(), 0);
    JsonWriter out;
    std::string error;
    if (execute_command(e, source, command, doc ? yyjson_doc_get_root(doc) : nullptr, out, &error) != VF_OK) {
        VF_WARN("input", "'{}' of {} failed: {}", command, of, error);
    }
    yyjson_doc_free(doc);
}

void press_action(VfEngine& e, usize index, std::string_view source) {
    InputAction& pressed = e.input.action(index);
    pressed.tapped = true;
    if (pressed.command.empty()) {
        return;
    }
    run_quiet(e, source, pressed.command, pressed.command_args, "an action");
}

bool actions_meet(const InputAction& a, const InputAction& b) {
    if (a.modes.empty() || b.modes.empty()) {
        return true;
    }
    return std::ranges::any_of(
        a.modes, [&](const std::string& m) { return std::ranges::find(b.modes, m) != b.modes.end(); });
}

std::vector<std::string> take_keys(InputRuntime& in, const InputAction& a) {
    std::vector<std::string> lost;
    for (usize i = 0; i < in.actions().size(); ++i) {
        InputAction& b = in.action(i);
        if (&b != &a && b.kind == VF_ACTION_BUTTON && actions_meet(a, b) &&
            std::erase_if(b.keys, [&](platform::Button k) {
                return std::ranges::find(a.keys, k) != a.keys.end();
            }) != 0) {
            lost.push_back(b.name);
        }
    }
    return lost;
}

std::vector<platform::Button> keys_with(const std::vector<platform::Button>& keys, platform::Button now) {
    std::vector<platform::Button> out{now};
    std::ranges::copy_if(keys, std::back_inserter(out), [now](platform::Button b) {
        return platform::is_pad(b) != platform::is_pad(now) && b != now;
    });
    return out;
}

std::string keys_text(const InputRuntime& in, std::string_view action) {
    static const ui::Translator words;
    const auto a = std::ranges::find(in.actions(), action, &InputAction::name);
    std::string out;
    if (a != in.actions().end()) {
        // Those of the device in the player's hands; all if it has none.
        const bool some =
            std::ranges::any_of(a->keys, [&](platform::Button b) { return platform::is_pad(b) == in.pad; });
        for (const platform::Button b : a->keys) {
            if (some && platform::is_pad(b) != in.pad) {
                continue;
            }
            const auto key = static_cast<platform::Key>(b);
            const bool arrow = key == platform::Key::Left || key == platform::Key::Right ||
                               key == platform::Key::Up || key == platform::Key::Down;
            std::string name = std::string(arrow ? "Arrow " : "") + platform::button_name(b);
            if (platform::is_pad(b)) { // "A", "LT", "Cross Up", "Stick Left"
                const bool cross = b >= platform::kButtonPadUp && b <= platform::kButtonPadRight;
                const bool stick = b >= platform::kButtonPadMoveUp && b <= platform::kButtonPadMoveRight;
                name = (cross ? "Cross " : stick ? "Stick " : "") + name.substr(stick ? 7 : 3);
            }
            out += (out.empty() ? "" : " / ") + std::string(words.tr(name.c_str()));
        }
    }
    return out;
}

void end_capture(VfEngine& e) {
    const KeyCapture done = std::exchange(e.input.capture, {});
    if (!done.command.empty()) {
        run_quiet(e, "user", done.command, done.command_args, "input.capture");
    }
}

bool capture_key(VfEngine& e, const platform::WindowEvents& ev) {
    InputRuntime& in = e.input;
    if (in.capture.action.empty()) {
        return false;
    }
    InputAction* a = in.find(in.capture.action);
    if (!a || ev.pressed.has(static_cast<platform::Button>(platform::Key::Escape))) {
        end_capture(e);
        return true;
    }
    for (platform::Button b = 1; b < platform::kButtonMouseMove; ++b) {
        if (ev.pressed.has(b)) {
            a->keys = keys_with(a->keys, b);
            take_keys(in, *a);
            std::string path, error;
            if (!save_player_keys(e, &path, &error)) {
                VF_WARN("input", "{}: {}", path, error);
            }
            end_capture(e);
            break;
        }
    }
    return true;
}

bool feed_window(VfEngine& e, const platform::WindowEvents& ev) {
    InputRuntime& in = e.input;
    std::vector<usize> pressed; // rarely anything: no memory is taken then
    bool escape = false;
    // Letters of a text field are no actions: only the mouse and gamepads are heard meanwhile.
    const bool typing = e.ui.ui && e.ui.ui->typing();
    const auto silent = [typing](platform::Button b) { return typing && b <= platform::kButtonAlt; };
    for (usize i = 0; i < in.actions().size(); ++i) {
        InputAction& a = in.action(i);
        const bool heard = in.heard(a);
        if (a.kind == VF_ACTION_MOTION) {
            for (const platform::Button b : a.keys) {
                const bool pad = b == platform::kButtonPadLook;
                a.x += !heard ? 0.0f : pad ? ev.look_dx : ev.mouse_dx;
                a.y += !heard ? 0.0f : pad ? ev.look_dy : ev.mouse_dy;
            }
            continue;
        }
        a.key_down = false;
        bool went = false;
        for (const platform::Button b : a.keys) {
            if (silent(b)) {
                continue;
            }
            a.key_down |= ev.held.has(b);
            went |= ev.pressed.has(b);
            escape |= heard && b == static_cast<platform::Button>(platform::Key::Escape);
        }
        if (heard && went) {
            pressed.push_back(i);
        }
    }
    // All of them were heard by the mode at the time of the poll, whatever their commands do to it:
    // the key that opens a menu must not close it at once.
    for (const usize i : pressed) {
        if (i < in.actions().size()) {
            press_action(e, i, "user");
        }
    }
    return escape;
}

void load_player_keys(VfEngine& e) {
    if (!e.window || e.editor || e.args.editor || e.input.actions().empty()) {
        return;
    }
    const std::string path = keys_file(e);
    std::string text, error;
    if (!platform::file_exists(path)) {
        return;
    }
    if (!platform::file_read_all(path, &text, kMaxKeysFile, &error)) {
        VF_WARN("input", "{}: {}", path, error);
        return;
    }
    std::vector<std::string> warnings;
    e.input.load_toml(text, path, &warnings);
    for (const std::string& w : warnings) {
        VF_WARN("input", "{}", w);
    }
}

bool save_player_keys(VfEngine& e, std::string* path, std::string* error) {
    if (e.replay.on()) {
        return true;
    }
    *path = keys_file(e);
    return platform::file_write_atomic(*path, e.input.to_toml(), error);
}

} // namespace vf
