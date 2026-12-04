#pragma once

#include "core/math.h"
#include "render/camera.h"

struct VfEngine;
namespace vf::platform {
struct WindowEvents;
}
namespace vf::render {
struct Scene;
}

// Viewport of the model editor (chapter 11, "Вьюпорт"): camera, overlays and clipping of the view
// of the active model. Shared by the window and offscreen rendering (view.screenshot), so
// commands and the mouse move the same camera.
namespace vf {

struct ViewState {
    render::OrbitCamera camera;
    bool grid = true;
    bool ao = true;
    bool clip = false; // show only clip_box (MagicaVoxel-style section)
    IBox clip_box{};
    u32 framed_doc = 0; // the document the camera was last fitted to (fitted once, on first sight)
};

// Mouse and keys of the window -> camera (Blender: MMB orbit, Shift+MMB pan, Ctrl+MMB or wheel
// zoom, Alt+LMB as MMB; numpad 1/3/7 views, Ctrl for the opposite side, 5 perspective/ortho,
// Home and numpad . fit the model).
void viewport_input(VfEngine& e, const platform::WindowEvents& ev, f32 viewport_height);
// The scene for the renderer: the active model with the view state. Fits the camera to a model
// seen for the first time.
render::Scene viewport_scene(VfEngine& e);
// Fits the camera to the active model's visible voxels (or the origin if it is empty).
void viewport_frame_model(VfEngine& e);

} // namespace vf
