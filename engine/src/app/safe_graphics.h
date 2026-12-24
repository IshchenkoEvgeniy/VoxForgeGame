#pragma once

#include "app/player_settings.h"
#include "core/types.h"

#include <string>
#include <string_view>

struct VfEngine;

// After a graphics card was lost, or the computer hung while a window was drawing, the next window with
// the same card draws the simple picture (docs/architecture/05-rendering.md; ADR-086). One file per card:
// %APPDATA%/VoxForge/graphics/<vendor>-<device>.toml. The settings of the player stay as they are.
namespace vf {

struct GraphicsRecord {
    std::string driver;
    bool open = false; // a window draws with it, or did when everything stopped
    bool lost = false;
    bool safe = false;
    u64 boot = 0; // when the computer started, seconds
};

enum class SafeReason : u8 { None, Kept, Lost, Hung };

// Whether a window that starts now has to be careful, from what the last one left behind.
SafeReason safe_reason(const GraphicsRecord& last, std::string_view driver, u64 boot);
PictureSettings safe_picture(PictureSettings s);

struct SafeGraphics {
    std::string path; // empty: no window
    GraphicsRecord record;
};

void open_graphics(VfEngine& e);                // the window has its card
void lose_graphics(VfEngine& e);                // the driver gave it up
void close_graphics(VfEngine& e);               // the window closes in order
void set_safe_graphics(VfEngine& e, bool safe); // view.settings {safe}

} // namespace vf
