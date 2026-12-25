#pragma once

#include "core/types.h"

#include <string>
#include <string_view>
#include <vector>

// Window + input events (SDL3). The Vulkan renderer (render/, phase 3 E1) draws into it; Vulkan
// types stay opaque here so that the platform layer does not depend on the renderer.
namespace vf::platform {

struct Window;

// Physical keys (scancodes, named after the US layout): hotkeys work the same with any keyboard
// layout, including Cyrillic. Text input goes to the UI through the raw event hook instead.
enum class Key : u8 {
    None,
    A,
    B,
    C,
    D,
    E,
    F,
    G,
    H,
    I,
    J,
    K,
    L,
    M,
    N,
    O,
    P,
    Q,
    R,
    S,
    T,
    U,
    V,
    W,
    X,
    Y,
    Z,
    D0,
    D1,
    D2,
    D3,
    D4,
    D5,
    D6,
    D7,
    D8,
    D9, // top row
    Kp0,
    Kp1,
    Kp2,
    Kp3,
    Kp4,
    Kp5,
    Kp6,
    Kp7,
    Kp8,
    Kp9,
    KpPeriod,
    KpPlus,
    KpMinus,
    KpMultiply,
    KpDivide,
    KpEnter,
    F1,
    F2,
    F3,
    F4,
    F5,
    F6,
    F7,
    F8,
    F9,
    F10,
    F11,
    F12,
    Escape,
    Enter,
    Tab,
    Space,
    Backspace,
    Delete,
    Insert,
    Home,
    End,
    PageUp,
    PageDown,
    Left,
    Right,
    Up,
    Down,
    Minus,
    Equals,
    Grave,
    LeftBracket,
    RightBracket,
    Slash,
    Backslash,
    Period,
    Comma,
    Semicolon,
    Count
};

// What an action of a game can be bound to: keys, and after them the modifiers alone and the mouse.
using Button = u8;
enum : Button {
    kButtonShift = static_cast<Button>(Key::Count),
    kButtonCtrl,
    kButtonAlt,
    kButtonMouseLeft,
    kButtonMouseRight,
    kButtonMouseMiddle,
    kButtonMouse4,
    kButtonMouse5,
    kButtonWheelUp,
    kButtonWheelDown,
    kButtonPadA, // gamepads, named after the Xbox layout; by place, not by letter
    kButtonPadB,
    kButtonPadX,
    kButtonPadY,
    kButtonPadLB,
    kButtonPadRB,
    kButtonPadLT,
    kButtonPadRT,
    kButtonPadBack,
    kButtonPadStart,
    kButtonPadLeftStick, // pressed in
    kButtonPadRightStick,
    kButtonPadUp, // the cross
    kButtonPadDown,
    kButtonPadLeft,
    kButtonPadRight,
    kButtonPadMoveUp, // the left stick, more than half way
    kButtonPadMoveDown,
    kButtonPadMoveLeft,
    kButtonPadMoveRight,
    kButtonMouseMove, // motions only, as the next one
    kButtonPadLook,   // the right stick
    kButtonCount
};
static_assert(kButtonCount <= 128); // ButtonSet
constexpr bool is_motion(Button b) {
    return b == kButtonMouseMove || b == kButtonPadLook;
}
constexpr bool is_pad(Button b) {
    return (b >= kButtonPadA && b <= kButtonPadMoveRight) || b == kButtonPadLook;
}
static_assert(kButtonCount <= 128);
const char* button_name(Button b);              // "W", "Shift", "MouseLeft", "WheelUp"; "" for 0
Button button_from_name(std::string_view name); // case-insensitive; 0 if unknown

struct ButtonSet {
    u64 bits[2] = {};
    void add(Button b) { bits[b >> 6] |= u64{1} << (b & 63); }
    void remove(Button b) { bits[b >> 6] &= ~(u64{1} << (b & 63)); }
    bool has(Button b) const { return (bits[b >> 6] >> (b & 63) & 1) != 0; }
};

// Modifier bits of a key press.
enum : u8 { kModShift = 1, kModCtrl = 2, kModAlt = 4 };

struct KeyPress {
    Key key = Key::None;
    u8 mods = 0; // kMod* held when the key went down
};

// Name of a key for keymaps and hints: "A", "1", "Numpad1", "F3", "Escape", ... ("" for None).
const char* key_name(Key key);
// The key with that name (case-insensitive); Key::None if unknown.
Key key_from_name(std::string_view name);

// Input of one poll: mouse motion and wheel are summed, key presses listed in order.
struct WindowEvents {
    bool quit_requested = false;                      // the window's close button
    bool resized = false;                             // the drawable size changed: rebuild the swapchain
    f32 mouse_x = 0, mouse_y = 0;                     // pixels, top-left origin (drawable size)
    f32 mouse_dx = 0, mouse_dy = 0;                   // motion this poll
    f32 wheel = 0;                                    // > 0: away from the user
    bool left = false, middle = false, right = false; // buttons held
    bool left_pressed = false, right_pressed = false; // went down during this poll
    bool left_released = false;                       // went up during this poll
    f32 pressure = 1.0f;                              // of the pen that draws (0..1); 1 for a mouse
    bool shift = false, ctrl = false, alt = false;    // modifiers held
    i8 move_x = 0, move_y = 0, move_z = 0;            // held D-A, E-Q, S-W: flying
    static constexpr u32 kMaxKeys = 16;
    u32 key_count = 0;
    KeyPress keys[kMaxKeys];
    // While window_text_input is on: what was typed (UTF-8), and all key presses with their repeats.
    std::string text;
    u32 edit_count = 0;
    KeyPress edits[kMaxKeys];
    f32 look_dx = 0, look_dy = 0; // of the right stick, as pixels of a mouse
    bool pad_used = false;        // a gamepad did something
    ButtonSet held, pressed;      // now; went down during this poll (the wheel too), even if up again
};

Window* window_create(const char* title, int width, int height, std::string* error);
void window_destroy(Window* window);
void window_poll(Window* window, WindowEvents* out);
// Hides the cursor and keeps it in the window: only motion counts. Let go while another window is active.
void window_capture_mouse(Window* window, bool on);
void window_text_input(Window* window, bool on); // letters arrive as WindowEvents::text
std::string clipboard_text();                    // "" without a window system
void set_clipboard_text(const std::string& text);
void window_set_fullscreen(Window* window, bool on); // the whole screen, without changing its mode
void window_set_title(Window* window, const char* title);
void window_pixel_size(Window* window, int* width, int* height); // drawable size; 0 when minimised

// Every SDL event of window_poll is also passed to `hook` (an `const SDL_Event*`), before it is
// turned into WindowEvents: the UI (Dear ImGui) reads text input, IME and its own focus from it.
using RawEventHook = void (*)(const void* sdl_event, void* user);
void window_set_event_hook(Window* window, RawEventHook hook, void* user);
// The SDL_Window* for UI backends.
void* window_native(Window* window);

// System file dialogs (non-blocking). `filters` must stay valid until the result arrives (use
// static arrays); pattern: extensions separated by ';' without dots, e.g. "toml" or "vox".
struct FileFilter {
    const char* name;
    const char* pattern;
};
void window_file_dialog(Window* window, u32 tag, bool save, const FileFilter* filters, int filter_count,
                        const char* default_path);
// A dialog finished since the last call: its tag and the chosen path ("" if cancelled).
bool window_file_dialog_result(Window* window, u32* tag, std::string* path);

// Instance extensions the window system needs (VK_KHR_surface, VK_KHR_win32_surface).
bool window_vulkan_extensions(std::vector<const char*>* out, std::string* error);
// Creates a VkSurfaceKHR for `instance` (a VkInstance); the caller destroys it.
bool window_vulkan_surface(Window* window, void* instance, u64* surface, std::string* error);

} // namespace vf::platform
