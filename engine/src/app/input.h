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
    void publish(); // start of a tick

  private:
    bool any(u32 flag) const;
    std::vector<InputAction> m_actions;
    std::vector<GameMode> m_modes;
    std::vector<std::string> m_stack;
    std::vector<VfActionState> m_states;
};

// An action goes down: remembered for the tick, its command runs now.
void press_action(VfEngine& e, usize index, std::string_view source);
// Input of one poll of the window. Returns true if an action uses Escape now.
bool feed_window(VfEngine& e, const platform::WindowEvents& ev);
void load_player_keys(VfEngine& e); // %APPDATA%/VoxForge/games/<game>/keys.toml; windowed games only
bool save_player_keys(VfEngine& e, std::string* path, std::string* error);

} // namespace vf
