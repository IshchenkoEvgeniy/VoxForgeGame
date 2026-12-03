#include "platform/window.h"

#include <SDL3/SDL.h>

namespace vf::platform {

struct Window {
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr; // placeholder until the Vulkan renderer exists
};

Window* window_create(const char* title, int width, int height, std::string* error) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        if (error) {
            *error = SDL_GetError();
        }
        return nullptr;
    }
    auto* w = new Window();
    w->window = SDL_CreateWindow(title, width, height, SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!w->window) {
        if (error) {
            *error = SDL_GetError();
        }
        delete w;
        SDL_Quit();
        return nullptr;
    }
    w->renderer = SDL_CreateRenderer(w->window, nullptr);
    if (w->renderer) {
        SDL_SetRenderVSync(w->renderer, 1);
    }
    return w;
}

void window_destroy(Window* w) {
    if (!w) {
        return;
    }
    if (w->renderer) {
        SDL_DestroyRenderer(w->renderer);
    }
    SDL_DestroyWindow(w->window);
    delete w;
    SDL_Quit();
}

void window_poll(Window* w, WindowEvents* out) {
    (void)w;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            out->quit_requested = true;
            break;
        case SDL_EVENT_KEY_DOWN:
            if (e.key.key == SDLK_ESCAPE) {
                out->quit_requested = true;
            }
            break;
        default:
            break;
        }
    }
}

void window_set_title(Window* w, const char* title) {
    SDL_SetWindowTitle(w->window, title);
}

void window_present_placeholder(Window* w, float r, float g, float b) {
    if (!w->renderer) {
        return;
    }
    SDL_SetRenderDrawColorFloat(w->renderer, r, g, b, 1.0f);
    SDL_RenderClear(w->renderer);
    SDL_RenderPresent(w->renderer);
}

} // namespace vf::platform
