#pragma once

#include <string>

// Window + input events (SDL3). Phase 0 draws a placeholder clear colour; the Vulkan renderer
// (roadmap phase 3, editor stage E1) will take over the surface.
namespace vf::platform {

struct Window;

struct WindowEvents {
    bool quit_requested = false;
};

Window* window_create(const char* title, int width, int height, std::string* error);
void window_destroy(Window* window);
void window_poll(Window* window, WindowEvents* out);
void window_set_title(Window* window, const char* title);
void window_present_placeholder(Window* window, float r, float g, float b);

} // namespace vf::platform
