#include "platform/window.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <algorithm>
#include <cmath>
#include <mutex>

namespace vf::platform {

struct Window {
    SDL_Window* window = nullptr;
    RawEventHook hook = nullptr;
    void* hook_user = nullptr;
    // File dialog results: SDL may call back from another thread.
    std::mutex dialog_mutex;
    bool dialog_done = false;
    u32 dialog_tag = 0;
    std::string dialog_path;
    bool dialog_open = false; // main thread only
    bool pen_down = false;
    f32 pen_pressure = 1.0f;
    std::vector<SDL_Gamepad*> pads; // all of them play
    ButtonSet pad_held;
    u64 polled = 0; // ns
};

Window* window_create(const char* title, int width, int height, std::string* error) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        if (error) {
            *error = SDL_GetError();
        }
        return nullptr;
    }
    SDL_InitSubSystem(SDL_INIT_GAMEPAD); // without it there are just no gamepads
    auto* w = new Window();
    w->window = SDL_CreateWindow(title, width, height,
                                 SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_VULKAN);
    if (!w->window) {
        if (error) {
            *error = SDL_GetError();
        }
        delete w;
        SDL_Quit();
        return nullptr;
    }
    return w;
}

void window_destroy(Window* w) {
    if (!w) {
        return;
    }
    for (SDL_Gamepad* p : w->pads) {
        SDL_CloseGamepad(p);
    }
    SDL_DestroyWindow(w->window);
    delete w;
    SDL_Quit();
}

namespace {

struct KeyInfo {
    SDL_Scancode scancode;
    const char* name;
};

// Indexed by Key; order must match the enum.
constexpr KeyInfo kKeys[] = {
    {SDL_SCANCODE_UNKNOWN, ""},
    {SDL_SCANCODE_A, "A"},
    {SDL_SCANCODE_B, "B"},
    {SDL_SCANCODE_C, "C"},
    {SDL_SCANCODE_D, "D"},
    {SDL_SCANCODE_E, "E"},
    {SDL_SCANCODE_F, "F"},
    {SDL_SCANCODE_G, "G"},
    {SDL_SCANCODE_H, "H"},
    {SDL_SCANCODE_I, "I"},
    {SDL_SCANCODE_J, "J"},
    {SDL_SCANCODE_K, "K"},
    {SDL_SCANCODE_L, "L"},
    {SDL_SCANCODE_M, "M"},
    {SDL_SCANCODE_N, "N"},
    {SDL_SCANCODE_O, "O"},
    {SDL_SCANCODE_P, "P"},
    {SDL_SCANCODE_Q, "Q"},
    {SDL_SCANCODE_R, "R"},
    {SDL_SCANCODE_S, "S"},
    {SDL_SCANCODE_T, "T"},
    {SDL_SCANCODE_U, "U"},
    {SDL_SCANCODE_V, "V"},
    {SDL_SCANCODE_W, "W"},
    {SDL_SCANCODE_X, "X"},
    {SDL_SCANCODE_Y, "Y"},
    {SDL_SCANCODE_Z, "Z"},
    {SDL_SCANCODE_0, "0"},
    {SDL_SCANCODE_1, "1"},
    {SDL_SCANCODE_2, "2"},
    {SDL_SCANCODE_3, "3"},
    {SDL_SCANCODE_4, "4"},
    {SDL_SCANCODE_5, "5"},
    {SDL_SCANCODE_6, "6"},
    {SDL_SCANCODE_7, "7"},
    {SDL_SCANCODE_8, "8"},
    {SDL_SCANCODE_9, "9"},
    {SDL_SCANCODE_KP_0, "Numpad0"},
    {SDL_SCANCODE_KP_1, "Numpad1"},
    {SDL_SCANCODE_KP_2, "Numpad2"},
    {SDL_SCANCODE_KP_3, "Numpad3"},
    {SDL_SCANCODE_KP_4, "Numpad4"},
    {SDL_SCANCODE_KP_5, "Numpad5"},
    {SDL_SCANCODE_KP_6, "Numpad6"},
    {SDL_SCANCODE_KP_7, "Numpad7"},
    {SDL_SCANCODE_KP_8, "Numpad8"},
    {SDL_SCANCODE_KP_9, "Numpad9"},
    {SDL_SCANCODE_KP_PERIOD, "NumpadPeriod"},
    {SDL_SCANCODE_KP_PLUS, "NumpadPlus"},
    {SDL_SCANCODE_KP_MINUS, "NumpadMinus"},
    {SDL_SCANCODE_KP_MULTIPLY, "NumpadMultiply"},
    {SDL_SCANCODE_KP_DIVIDE, "NumpadDivide"},
    {SDL_SCANCODE_KP_ENTER, "NumpadEnter"},
    {SDL_SCANCODE_F1, "F1"},
    {SDL_SCANCODE_F2, "F2"},
    {SDL_SCANCODE_F3, "F3"},
    {SDL_SCANCODE_F4, "F4"},
    {SDL_SCANCODE_F5, "F5"},
    {SDL_SCANCODE_F6, "F6"},
    {SDL_SCANCODE_F7, "F7"},
    {SDL_SCANCODE_F8, "F8"},
    {SDL_SCANCODE_F9, "F9"},
    {SDL_SCANCODE_F10, "F10"},
    {SDL_SCANCODE_F11, "F11"},
    {SDL_SCANCODE_F12, "F12"},
    {SDL_SCANCODE_ESCAPE, "Escape"},
    {SDL_SCANCODE_RETURN, "Enter"},
    {SDL_SCANCODE_TAB, "Tab"},
    {SDL_SCANCODE_SPACE, "Space"},
    {SDL_SCANCODE_BACKSPACE, "Backspace"},
    {SDL_SCANCODE_DELETE, "Delete"},
    {SDL_SCANCODE_INSERT, "Insert"},
    {SDL_SCANCODE_HOME, "Home"},
    {SDL_SCANCODE_END, "End"},
    {SDL_SCANCODE_PAGEUP, "PageUp"},
    {SDL_SCANCODE_PAGEDOWN, "PageDown"},
    {SDL_SCANCODE_LEFT, "Left"},
    {SDL_SCANCODE_RIGHT, "Right"},
    {SDL_SCANCODE_UP, "Up"},
    {SDL_SCANCODE_DOWN, "Down"},
    {SDL_SCANCODE_MINUS, "Minus"},
    {SDL_SCANCODE_EQUALS, "Equals"},
    {SDL_SCANCODE_GRAVE, "Grave"},
    {SDL_SCANCODE_LEFTBRACKET, "LeftBracket"},
    {SDL_SCANCODE_RIGHTBRACKET, "RightBracket"},
    {SDL_SCANCODE_SLASH, "Slash"},
    {SDL_SCANCODE_BACKSLASH, "Backslash"},
    {SDL_SCANCODE_PERIOD, "Period"},
    {SDL_SCANCODE_COMMA, "Comma"},
    {SDL_SCANCODE_SEMICOLON, "Semicolon"},
};
static_assert(sizeof(kKeys) / sizeof(kKeys[0]) == static_cast<usize>(Key::Count), "kKeys must match Key");

constexpr Button kMouseButtons[] = {kButtonMouseLeft, kButtonMouseMiddle, kButtonMouseRight, kButtonMouse4,
                                    kButtonMouse5}; // by number of SDL, from 1

Button map_modifier(SDL_Scancode sc) {
    return sc == SDL_SCANCODE_LSHIFT || sc == SDL_SCANCODE_RSHIFT ? kButtonShift
           : sc == SDL_SCANCODE_LCTRL || sc == SDL_SCANCODE_RCTRL ? kButtonCtrl
           : sc == SDL_SCANCODE_LALT || sc == SDL_SCANCODE_RALT   ? kButtonAlt
                                                                  : Button{0};
}

Key map_scancode(SDL_Scancode sc) {
    for (usize i = 1; i < static_cast<usize>(Key::Count); ++i) {
        if (kKeys[i].scancode == sc) {
            return static_cast<Key>(i);
        }
    }
    return Key::None;
}

char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

} // namespace

const char* key_name(Key key) {
    const usize i = static_cast<usize>(key);
    return i < static_cast<usize>(Key::Count) ? kKeys[i].name : "";
}

Key key_from_name(std::string_view name) {
    for (usize i = 1; i < static_cast<usize>(Key::Count); ++i) {
        const std::string_view n = kKeys[i].name;
        if (n.size() != name.size()) {
            continue;
        }
        bool same = true;
        for (usize c = 0; c < n.size() && same; ++c) {
            same = lower(n[c]) == lower(name[c]);
        }
        if (same) {
            return static_cast<Key>(i);
        }
    }
    return Key::None;
}

const char* button_name(Button b) {
    constexpr const char* kNames[] = {
        "Shift",     "Ctrl",     "Alt",          "MouseLeft",     "MouseRight",  "MouseMiddle",
        "Mouse4",    "Mouse5",   "WheelUp",      "WheelDown",     "PadA",        "PadB",
        "PadX",      "PadY",     "PadLB",        "PadRB",         "PadLT",       "PadRT",
        "PadBack",   "PadStart", "PadLeftStick", "PadRightStick", "PadUp",       "PadDown",
        "PadLeft",   "PadRight", "PadMoveUp",    "PadMoveDown",   "PadMoveLeft", "PadMoveRight",
        "MouseMove", "PadLook"};
    static_assert(std::size(kNames) == kButtonCount - kButtonShift);
    return b < kButtonShift   ? key_name(static_cast<Key>(b))
           : b < kButtonCount ? kNames[b - kButtonShift]
                              : "";
}

Button button_from_name(std::string_view name) {
    const auto same = [&](std::string_view s) {
        return s.size() == name.size() && std::equal(s.begin(), s.end(), name.begin(), [](char x, char y) {
                   return SDL_tolower(static_cast<unsigned char>(x)) ==
                          SDL_tolower(static_cast<unsigned char>(y));
               });
    };
    for (Button b = 1; b < kButtonCount; ++b) {
        if (same(button_name(b))) {
            return b;
        }
    }
    return 0;
}

void window_capture_mouse(Window* w, bool on) {
    if (SDL_GetWindowRelativeMouseMode(w->window) != on) {
        SDL_SetWindowRelativeMouseMode(w->window, on);
        SDL_GetRelativeMouseState(nullptr, nullptr); // the way to the middle is no motion
    }
}

void window_text_input(Window* w, bool on) {
    if (SDL_TextInputActive(w->window) != on) {
        on ? SDL_StartTextInput(w->window) : SDL_StopTextInput(w->window);
    }
}

std::string clipboard_text() {
    char* s = SDL_GetClipboardText();
    std::string out = s ? s : "";
    SDL_free(s);
    return out;
}

void set_clipboard_text(const std::string& text) {
    SDL_SetClipboardText(text.c_str());
}

static void poll_pads(Window* w, WindowEvents* out) {
    constexpr struct {
        SDL_GamepadButton from;
        Button to;
    } kPad[] = {{SDL_GAMEPAD_BUTTON_SOUTH, kButtonPadA},
                {SDL_GAMEPAD_BUTTON_EAST, kButtonPadB},
                {SDL_GAMEPAD_BUTTON_WEST, kButtonPadX},
                {SDL_GAMEPAD_BUTTON_NORTH, kButtonPadY},
                {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, kButtonPadLB},
                {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, kButtonPadRB},
                {SDL_GAMEPAD_BUTTON_BACK, kButtonPadBack},
                {SDL_GAMEPAD_BUTTON_START, kButtonPadStart},
                {SDL_GAMEPAD_BUTTON_LEFT_STICK, kButtonPadLeftStick},
                {SDL_GAMEPAD_BUTTON_RIGHT_STICK, kButtonPadRightStick},
                {SDL_GAMEPAD_BUTTON_DPAD_UP, kButtonPadUp},
                {SDL_GAMEPAD_BUTTON_DPAD_DOWN, kButtonPadDown},
                {SDL_GAMEPAD_BUTTON_DPAD_LEFT, kButtonPadLeft},
                {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, kButtonPadRight}};
    constexpr f32 kHalf = 0.5f, kStill = 0.15f, kLook = 1100; // pixels a second with the stick at its end
    const u64 now = SDL_GetTicksNS();
    const f32 dt = w->polled == 0 ? 0.0f : std::min(static_cast<f32>(now - w->polled) / 1e9f, 0.1f);
    w->polled = now;
    ButtonSet held;
    for (SDL_Gamepad* p : w->pads) {
        for (const auto& b : kPad) {
            if (SDL_GetGamepadButton(p, b.from)) {
                held.add(b.to);
            }
        }
        const auto axis = [p](SDL_GamepadAxis a) {
            return static_cast<f32>(SDL_GetGamepadAxis(p, a)) / 32767.0f;
        };
        const auto past = [&](f32 v, Button b) {
            if (v > kHalf) {
                held.add(b);
            }
        };
        past(axis(SDL_GAMEPAD_AXIS_LEFT_TRIGGER), kButtonPadLT);
        past(axis(SDL_GAMEPAD_AXIS_RIGHT_TRIGGER), kButtonPadRT);
        const f32 x = axis(SDL_GAMEPAD_AXIS_LEFTX), y = axis(SDL_GAMEPAD_AXIS_LEFTY);
        past(-y, kButtonPadMoveUp);
        past(y, kButtonPadMoveDown);
        past(-x, kButtonPadMoveLeft);
        past(x, kButtonPadMoveRight);
        const f32 lx = axis(SDL_GAMEPAD_AXIS_RIGHTX), ly = axis(SDL_GAMEPAD_AXIS_RIGHTY);
        if (const f32 far = std::min(std::hypot(lx, ly), 1.0f); far > kStill) {
            const f32 part = (far - kStill) / (1 - kStill); // fine near the middle
            out->look_dx += lx / far * part * part * kLook * dt;
            out->look_dy += ly / far * part * part * kLook * dt;
            out->pad_used = true;
        }
    }
    for (u32 i = 0; i < std::size(held.bits); ++i) {
        out->held.bits[i] |= held.bits[i];
        out->pressed.bits[i] |= held.bits[i] & ~w->pad_held.bits[i];
        out->pad_used |= held.bits[i] != 0;
    }
    w->pad_held = held;
}

void window_set_event_hook(Window* w, RawEventHook hook, void* user) {
    w->hook = hook;
    w->hook_user = user;
}

void* window_native(Window* w) {
    return w->window;
}

void window_poll(Window* w, WindowEvents* out) {
    // Window coordinates -> drawable pixels (high-DPI displays).
    int ww = 1, wh = 1, pw = 1, ph = 1;
    SDL_GetWindowSize(w->window, &ww, &wh);
    SDL_GetWindowSizeInPixels(w->window, &pw, &ph);
    const f32 sx = ww > 0 ? static_cast<f32>(pw) / static_cast<f32>(ww) : 1.0f;
    const f32 sy = wh > 0 ? static_cast<f32>(ph) / static_cast<f32>(wh) : 1.0f;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (w->hook) {
            w->hook(&e, w->hook_user);
        }
        switch (e.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            out->quit_requested = true;
            break;
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WINDOW_RESTORED:
            out->resized = true;
            break;
        case SDL_EVENT_MOUSE_MOTION:
            out->mouse_dx += e.motion.xrel * sx;
            out->mouse_dy += e.motion.yrel * sy;
            break;
        // SDL also turns a pen into mouse events: only its pressure is read here.
        case SDL_EVENT_PEN_DOWN:
            w->pen_down = true;
            break;
        case SDL_EVENT_PEN_UP:
            w->pen_down = false;
            break;
        case SDL_EVENT_PEN_AXIS:
            if (e.paxis.axis == SDL_PEN_AXIS_PRESSURE) {
                w->pen_pressure = e.paxis.value;
            }
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            out->wheel += e.wheel.y;
            if (e.wheel.y != 0) {
                out->pressed.add(e.wheel.y > 0 ? kButtonWheelUp : kButtonWheelDown);
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            out->left_pressed |= e.button.button == SDL_BUTTON_LEFT;
            out->right_pressed |= e.button.button == SDL_BUTTON_RIGHT;
            if (e.button.button >= 1 && e.button.button <= std::size(kMouseButtons)) {
                out->pressed.add(kMouseButtons[e.button.button - 1]);
            }
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
            out->left_released |= e.button.button == SDL_BUTTON_LEFT;
            break;
        case SDL_EVENT_GAMEPAD_ADDED:
            if (SDL_Gamepad* p = SDL_OpenGamepad(e.gdevice.which)) {
                w->pads.push_back(p);
            }
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            std::erase_if(w->pads, [&](SDL_Gamepad* p) {
                const bool gone = SDL_GetGamepadID(p) == e.gdevice.which;
                if (gone) {
                    SDL_CloseGamepad(p);
                }
                return gone;
            });
            break;
        case SDL_EVENT_TEXT_INPUT:
            out->text += e.text.text;
            break;
        case SDL_EVENT_KEY_DOWN: {
            const Key k = map_scancode(e.key.scancode);
            if (const Button b = map_modifier(e.key.scancode); !e.key.repeat && (b != 0 || k != Key::None)) {
                out->pressed.add(b != 0 ? b : static_cast<Button>(k));
            }
            u8 mods = 0;
            mods |= (e.key.mod & SDL_KMOD_SHIFT) ? kModShift : 0;
            mods |= (e.key.mod & SDL_KMOD_CTRL) ? kModCtrl : 0;
            mods |= (e.key.mod & SDL_KMOD_ALT) ? kModAlt : 0;
            if (!e.key.repeat && k != Key::None && out->key_count < WindowEvents::kMaxKeys) {
                out->keys[out->key_count++] = KeyPress{k, mods};
            }
            if (k != Key::None && out->edit_count < WindowEvents::kMaxKeys) {
                out->edits[out->edit_count++] = KeyPress{k, mods};
            }
            break;
        }
        default:
            break;
        }
    }
    f32 mx = 0, my = 0;
    const SDL_MouseButtonFlags buttons = SDL_GetMouseState(&mx, &my);
    out->mouse_x = mx * sx;
    out->mouse_y = my * sy;
    out->left = (buttons & SDL_BUTTON_LMASK) != 0;
    out->pressure = w->pen_down ? w->pen_pressure : 1.0f;
    out->middle = (buttons & SDL_BUTTON_MMASK) != 0;
    out->right = (buttons & SDL_BUTTON_RMASK) != 0;
    const SDL_Keymod mod = SDL_GetModState();
    out->shift = (mod & SDL_KMOD_SHIFT) != 0;
    out->ctrl = (mod & SDL_KMOD_CTRL) != 0;
    out->alt = (mod & SDL_KMOD_ALT) != 0;
    const bool* held = SDL_GetKeyboardState(nullptr);
    const auto pair = [held](SDL_Scancode plus, SDL_Scancode minus) {
        return static_cast<i8>(static_cast<int>(held[plus]) - static_cast<int>(held[minus]));
    };
    int key_count = 0;
    const bool* all = SDL_GetKeyboardState(&key_count);
    for (int sc = 0; sc < key_count; ++sc) {
        if (all[sc]) {
            const Button b = map_modifier(static_cast<SDL_Scancode>(sc));
            out->held.add(b != 0 ? b : static_cast<Button>(map_scancode(static_cast<SDL_Scancode>(sc))));
        }
    }
    for (u32 i = 0; i < std::size(kMouseButtons); ++i) {
        if ((buttons & SDL_BUTTON_MASK(static_cast<int>(i) + 1)) != 0) {
            out->held.add(kMouseButtons[i]);
        }
    }
    out->held.remove(0); // a key without a name
    poll_pads(w, out);
    out->move_x = pair(SDL_SCANCODE_D, SDL_SCANCODE_A);
    out->move_y = pair(SDL_SCANCODE_E, SDL_SCANCODE_Q);
    out->move_z = pair(SDL_SCANCODE_S, SDL_SCANCODE_W);
}

namespace {

struct DialogRequest {
    Window* window;
    u32 tag;
};

void SDLCALL dialog_done(void* user, const char* const* files, int /*filter*/) {
    auto* req = static_cast<DialogRequest*>(user);
    Window* w = req->window;
    {
        std::lock_guard<std::mutex> lock(w->dialog_mutex);
        w->dialog_done = true;
        w->dialog_tag = req->tag;
        w->dialog_path = files && files[0] ? files[0] : "";
    }
    delete req;
}

} // namespace

void window_file_dialog(Window* w, u32 tag, bool save, const FileFilter* filters, int filter_count,
                        const char* default_path) {
    if (w->dialog_open) {
        return; // one at a time
    }
    w->dialog_open = true;
    static_assert(sizeof(FileFilter) == sizeof(SDL_DialogFileFilter),
                  "FileFilter mirrors SDL_DialogFileFilter");
    const auto* f = reinterpret_cast<const SDL_DialogFileFilter*>(filters);
    auto* req = new DialogRequest{w, tag};
    if (save) {
        SDL_ShowSaveFileDialog(dialog_done, req, w->window, f, filter_count, default_path);
    } else {
        SDL_ShowOpenFileDialog(dialog_done, req, w->window, f, filter_count, default_path, false);
    }
}

bool window_file_dialog_result(Window* w, u32* tag, std::string* path) {
    std::lock_guard<std::mutex> lock(w->dialog_mutex);
    if (!w->dialog_done) {
        return false;
    }
    w->dialog_done = false;
    w->dialog_open = false;
    *tag = w->dialog_tag;
    *path = std::move(w->dialog_path);
    w->dialog_path.clear();
    return true;
}

void window_set_fullscreen(Window* w, bool on) {
    if (((SDL_GetWindowFlags(w->window) & SDL_WINDOW_FULLSCREEN) != 0) != on) {
        SDL_SetWindowFullscreen(w->window, on);
    }
}

void window_set_title(Window* w, const char* title) {
    SDL_SetWindowTitle(w->window, title);
}

void window_pixel_size(Window* w, int* width, int* height) {
    *width = 0;
    *height = 0;
    if ((SDL_GetWindowFlags(w->window) & SDL_WINDOW_MINIMIZED) == 0) {
        SDL_GetWindowSizeInPixels(w->window, width, height);
    }
}

bool window_vulkan_extensions(std::vector<const char*>* out, std::string* error) {
    Uint32 count = 0;
    const char* const* names = SDL_Vulkan_GetInstanceExtensions(&count);
    if (!names) {
        *error = std::string("SDL cannot use Vulkan: ") + SDL_GetError();
        return false;
    }
    out->assign(names, names + count);
    return true;
}

bool window_vulkan_surface(Window* w, void* instance, u64* surface, std::string* error) {
    VkSurfaceKHR s{}; // SDL declares the handle type without vulkan.h
    if (!SDL_Vulkan_CreateSurface(w->window, static_cast<VkInstance>(instance), nullptr, &s)) {
        *error = std::string("cannot create a Vulkan surface for the window: ") + SDL_GetError();
        return false;
    }
    *surface = reinterpret_cast<u64>(s);
    return true;
}

} // namespace vf::platform
