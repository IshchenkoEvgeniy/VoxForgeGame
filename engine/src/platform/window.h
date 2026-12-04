#pragma once

#include "core/types.h"

#include <string>
#include <vector>

// Window + input events (SDL3). The Vulkan renderer (render/, phase 3 E1) draws into it; Vulkan
// types stay opaque here so that the platform layer does not depend on the renderer.
namespace vf::platform {

struct Window;

// Keys the viewport reacts to (Blender layout; the top-row digits stand in for the numpad on
// laptops).
enum class Key : u8 { Num1, Num3, Num5, Num7, NumPeriod, Home };

// Input of one poll: mouse motion and wheel are summed, key presses listed in order.
struct WindowEvents {
    bool quit_requested = false;
    bool resized = false;                             // the drawable size changed: rebuild the swapchain
    f32 mouse_x = 0, mouse_y = 0;                     // pixels, top-left origin (drawable size)
    f32 mouse_dx = 0, mouse_dy = 0;                   // motion this poll
    f32 wheel = 0;                                    // > 0: away from the user
    bool left = false, middle = false, right = false; // buttons held
    bool shift = false, ctrl = false, alt = false;    // modifiers held
    static constexpr u32 kMaxKeys = 16;
    u32 key_count = 0;
    Key keys[kMaxKeys];
};

Window* window_create(const char* title, int width, int height, std::string* error);
void window_destroy(Window* window);
void window_poll(Window* window, WindowEvents* out);
void window_set_title(Window* window, const char* title);
void window_pixel_size(Window* window, int* width, int* height); // drawable size; 0 when minimised

// Instance extensions the window system needs (VK_KHR_surface, VK_KHR_win32_surface).
bool window_vulkan_extensions(std::vector<const char*>* out, std::string* error);
// Creates a VkSurfaceKHR for `instance` (a VkInstance); the caller destroys it.
bool window_vulkan_surface(Window* window, void* instance, u64* surface, std::string* error);

} // namespace vf::platform
