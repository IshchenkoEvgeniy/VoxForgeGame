#pragma once

#include "core/types.h"

#include <string>
#include <string_view>

struct VfEngine;

// What a player sets up for this computer (docs/architecture/10-game-modes.md, "Настройки игрока"; ADR-067).
// The engine knows the picture and how to keep values in a file; which settings a game offers, and the
// screen for them, belong to the game.
namespace vf {

struct PictureSettings { // view.settings; ambient occlusion is ViewState::ao
    bool vsync = true;
    bool fullscreen = false;
    u32 max_fps = 0;     // 0: no limit
    f32 scale = 1.0f;    // of the world's picture in the window; the interface stays sharp
    f32 far = 0;         // metres of simplified land beyond the loaded chunks; 0: none, fog closes there
    f32 plants = 0;      // metres at which grass and flowers are gone; 0: never
    f32 leaves = 96;     // metres from which leaves are drawn without holes; 0: all of them
    u32 shadows = 2;     // shadow maps of the sun, 0, 2 (72 m) or 3 (200 m); only while the clock runs
    f32 ui_scale = 1.0f; // of the game's screens
};

// Tells the window and the renderer.
void apply_picture_settings(VfEngine& e);

// Resources of the game that the player's computer keeps: %APPDATA%/VoxForge/games/<game>/player/*.toml.
// Windowed games only: scenarios and tools always start from the values of the content.
bool keeps_player_files(const VfEngine& e);
[[nodiscard]] bool save_player_resource(VfEngine& e, std::string_view name, std::string* path,
                                        std::string* error);
void load_player_resources(VfEngine& e); // a field that does not fit any more is left out with a warning

} // namespace vf
