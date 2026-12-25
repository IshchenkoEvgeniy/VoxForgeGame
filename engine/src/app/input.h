#pragma once

#include "vf/vf_api.h"

#include "core/types.h"
#include "platform/window.h"

#include <string>
#include <string_view>
#include <vector>

struct VfEngine;

namespace vf {

// Actions and the stack of modes (docs/architecture/10-game-modes.md; ADR-058). Keys of the window
// and the command input.action feed the same actions; the simulation sees them once per tick.
struct InputAction {
    std::string name, doc, command, command_args;
    u32 kind = VF_ACTION_BUTTON;
    std::vector<platform::Button> defaults, keys;
    std::vector<std::string> modes;
    bool declared = false; // by the running game module

    bool key_down = false, fed_down = false; // held now: by a key, by a command
    bool tapped = false;                     // went down since the last tick
    f32 x = 0, y = 0;                        // motion since the last tick
    u32 flags = 0;                           // VF_ACTION_* of the current tick
};

struct GameMode {
    std::string name, doc;
    u32 flags = 0; // VF_MODE_*
    bool declared = false;
};

// The next key or button of the window becomes the key of an action (input.capture). Escape keeps the old
// one.
struct KeyCapture {
    std::string action, command, command_args; // the command runs when it is over
};

class InputRuntime {
  public:
    static constexpr usize kMaxActions = 256, kMaxModes = 64, kMaxKeys = 8;

    // Registration. A reloaded game declares everything again: what it leaves out is gone, the rest
    // keeps its state and the player's keys.
    void begin_registration();
    void end_registration();
    [[nodiscard]] bool define_mode(const VfModeDesc& d, std::string* error);
    [[nodiscard]] bool add_action(const VfActionDesc& d, std::string* error);

    const std::vector<InputAction>& actions() const { return m_actions; }
    const std::vector<GameMode>& modes() const { return m_modes; }
    InputAction& action(usize i) { return m_actions[i]; }
    InputAction* find(std::string_view name);
    const GameMode* find_mode(std::string_view name) const;
    bool heard(const InputAction& a) const; // in the mode on top

    // Modes, bottom first.
    const std::vector<std::string>& stack() const { return m_stack; }
    bool in_stack(std::string_view mode) const;
    void push(std::string_view mode);
    void pop() { m_stack.pop_back(); }
    void clear_stack() { m_stack.clear(); }
    bool paused() const { return any(VF_MODE_PAUSE); }
    bool captures_mouse() const; // the mode on top

    // The player's keys: `keys` instead of the defaults. Only differences are written.
    std::string to_toml() const;
    void load_toml(std::string_view text, std::string_view source, std::vector<std::string>* warnings);

    const std::vector<VfActionState>& states() const { return m_states; }
    void publish();                                   // start of a tick
    void set_state(usize i, u32 flags, f32 x, f32 y); // instead of what was published: a replay
    KeyCapture capture;                               // action empty: no
    bool pad = false; // the player holds a gamepad now: hints name its buttons

  private:
    bool any(u32 flag) const;
    std::vector<InputAction> m_actions;
    std::vector<GameMode> m_modes;
    std::vector<std::string> m_stack;
    std::vector<VfActionState> m_states;
};

bool capture_key(VfEngine& e, const platform::WindowEvents& ev); // true: waits, the input is used up
void end_capture(VfEngine& e);
bool actions_meet(const InputAction& a, const InputAction& b); // both can be heard at the same time
// `now` instead of the keys of the same device: a new key leaves the button of the gamepad alone.
std::vector<platform::Button> keys_with(const std::vector<platform::Button>& keys, platform::Button now);
// Takes the keys of `a` away from what is heard together with it. Returns who lost one.
std::vector<std::string> take_keys(InputRuntime& in, const InputAction& a);
// "Space", "LMB / F": for the screens of the game, in the language of the player.
std::string keys_text(const InputRuntime& in, std::string_view action);

// An action goes down: remembered for the tick, its command runs now.
void press_action(VfEngine& e, usize index, std::string_view source);
// Input of one poll of the window. Returns true if an action uses Escape now.
bool feed_window(VfEngine& e, const platform::WindowEvents& ev);
void load_player_keys(VfEngine& e); // %APPDATA%/VoxForge/games/<game>/keys.toml; windowed games only
bool save_player_keys(VfEngine& e, std::string* path, std::string* error);

} // namespace vf
