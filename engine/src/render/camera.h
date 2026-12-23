#pragma once

#include "render/math3d.h"

// Orbit camera of the editor viewport (Blender-style: orbit around a target, pan, zoom, numpad
// views, perspective / orthographic). World units are voxels of the model; Y is up, the model
// faces +Z (chapter 11). docs/architecture/11-voxel-editor.md, "Вьюпорт".
namespace vf::render {

struct OrbitCamera {
    Vec3 target{0, 0, 0};
    Vec3 fine{0, 0, 0}; // what `target` lost by rounding: far from the origin f32 has steps of millimetres
    f32 yaw = 0.0f;     // radians around +Y; 0 looks at the model's front (from +Z towards -Z)
    f32 pitch = 0.0f;   // radians; positive looks down from above
    f32 distance = 64.0f;
    bool ortho = false;
    f32 fov_y = 0.6981317f; // 40 degrees

    Vec3 forward() const; // unit view direction
    Vec3 eye() const;
    Mat4 view() const;
    Mat4 projection(f32 aspect) const;
    Mat4 view_projection(f32 aspect) const { return projection(aspect) * view(); }

    // Mouse-driven moves; dx, dy in pixels, `height` the viewport height in pixels.
    void orbit(f32 dx, f32 dy);
    void pan(f32 dx, f32 dy, f32 height);
    void zoom(f32 steps); // > 0 zooms in
    // Fits the box [min, max] (voxel corners) into view, keeping the direction.
    void frame(Vec3 min, Vec3 max);
    // Blender numpad views: front (1), right (3), top (7); `opposite` = with Ctrl (back, left, bottom).
    enum class View { Front, Right, Top, ThreeQuarter };
    void set_view(View v, bool opposite);
    static bool parse_view(const char* name, View* out, bool* opposite);
};

} // namespace vf::render
