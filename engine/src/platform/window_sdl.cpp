#include "platform/window.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

namespace vf::platform {

struct Window {
    SDL_Window* window = nullptr;
};

Window* window_create(const char* title, int width, int height, std::string* error) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        if (error) {
            *error = SDL_GetError();
        }
        return nullptr;
    }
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
    SDL_DestroyWindow(w->window);
    delete w;
    SDL_Quit();
}

namespace {

bool map_key(SDL_Keycode k, Key* out) {
    switch (k) {
    case SDLK_KP_1:
    case SDLK_1:
        *out = Key::Num1;
        return true;
    case SDLK_KP_3:
    case SDLK_3:
        *out = Key::Num3;
        return true;
    case SDLK_KP_5:
    case SDLK_5:
        *out = Key::Num5;
        return true;
    case SDLK_KP_7:
    case SDLK_7:
        *out = Key::Num7;
        return true;
    case SDLK_KP_PERIOD:
        *out = Key::NumPeriod;
        return true;
    case SDLK_HOME:
        *out = Key::Home;
        return true;
    default:
        return false;
    }
}

} // namespace

void window_poll(Window* w, WindowEvents* out) {
    // Window coordinates -> drawable pixels (high-DPI displays).
    int ww = 1, wh = 1, pw = 1, ph = 1;
    SDL_GetWindowSize(w->window, &ww, &wh);
    SDL_GetWindowSizeInPixels(w->window, &pw, &ph);
    const f32 sx = ww > 0 ? static_cast<f32>(pw) / static_cast<f32>(ww) : 1.0f;
    const f32 sy = wh > 0 ? static_cast<f32>(ph) / static_cast<f32>(wh) : 1.0f;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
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
        case SDL_EVENT_MOUSE_WHEEL:
            out->wheel += e.wheel.y;
            break;
        case SDL_EVENT_KEY_DOWN: {
            if (e.key.key == SDLK_ESCAPE) {
                out->quit_requested = true;
            }
            Key k;
            if (!e.key.repeat && map_key(e.key.key, &k) && out->key_count < WindowEvents::kMaxKeys) {
                out->keys[out->key_count++] = k;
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
    out->middle = (buttons & SDL_BUTTON_MMASK) != 0;
    out->right = (buttons & SDL_BUTTON_RMASK) != 0;
    const SDL_Keymod mod = SDL_GetModState();
    out->shift = (mod & SDL_KMOD_SHIFT) != 0;
    out->ctrl = (mod & SDL_KMOD_CTRL) != 0;
    out->alt = (mod & SDL_KMOD_ALT) != 0;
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
