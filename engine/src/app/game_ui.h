#pragma once

#include "render/renderer.h"
#include "ui/game_ui.h"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

struct VfEngine;
namespace vf::platform {
struct WindowEvents;
}

namespace vf {

// Screens of the game from its packs (docs/architecture/10-game-modes.md, "Экраны"; ADR-064):
// <pack>/ui/screens.toml names them and the modes that show them, <pack>/ui/<name>.rml is what they look
// like. Every resource of the game is a data model with the resource's name.
struct UiRuntime {
    struct Screen {
        std::string name;               // "pack:hud"
        std::vector<std::string> modes; // shown while one of them is on top of the stack
    };
    std::unique_ptr<ui::GameUi> ui; // null: the game has no screens
    std::vector<Screen> screens;
    u32 width = 1280, height = 720;
    bool mouse = false; // the screens have it
    bool pad = false;   // the gamepad moves it, not the mouse
};

// After the game and its content; again after a hot reload. The old screens stay if a file is wrong.
[[nodiscard]] bool load_game_ui(VfEngine& e, std::string* error);
void unload_game_ui(VfEngine& e);
// Shows the screens of the mode on top and lays them out for a picture of this size.
void update_game_ui(VfEngine& e, u32 width, u32 height);
// True: a text field took Escape.
bool feed_game_ui(VfEngine& e, const platform::WindowEvents& ev);
// Runs what the screens asked for. Errors go to `errors`, or to the log.
void run_ui_commands(VfEngine& e, std::string_view source, std::vector<std::string>* errors = nullptr);

} // namespace vf
