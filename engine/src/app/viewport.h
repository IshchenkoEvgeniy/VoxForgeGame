#pragma once

#include "vf/vf_api.h"

#include "core/math.h"
#include "model/image.h"
#include "model/rig.h"
#include "render/camera.h"
#include "render/lighting.h"
#include "render/math3d.h"

#include <string>
#include <vector>

struct VfEngine;
namespace vf::platform {
struct WindowEvents;
}
namespace vf::world {
struct VoxelRayHit;
}
namespace vf::model {
struct Model;
struct Part;
} // namespace vf::model
namespace vf::render {
struct PartInstance;
struct Scene;
} // namespace vf::render

// Viewport of the model editor (chapter 11, "Вьюпорт"): camera, overlays and clipping of the view
// of the active model. Shared by the window and offscreen rendering (view.screenshot), so
// commands and the mouse move the same camera.
namespace vf {

struct ViewState {
    render::OrbitCamera camera;
    bool grid = true;
    bool ao = true;
    bool selection = true; // tint the selected voxels
    bool xray = false;     // the model see-through (Alt+Z)
    render::Lighting light;
    bool clip = false; // show only clip_box (MagicaVoxel-style section)
    IBox clip_box{};
    bool pose = false;    // show the pose of the document (Pose mode), not the parts at rest
    bool playing = false; // the shown clip runs (real time: the view only, never the simulation)
    u64 play_ns = 0;      // when it started
    f64 play_from = 0;    // and at which second of the clip
    i32 onion_before = 0, onion_after = 0, onion_step = 2; // ghosts of frames around the shown one
    std::vector<u32> local;                                // Local view: only these parts (empty: all)
    model::Vec3 cursor{}; // 3D cursor: where bones appear, a centre for transforms
    // Reference pictures of the shown model, read when they are first drawn (reduced to 1024 px).
    struct PictureFile {
        u32 key = 0, doc = 0;
        std::string path;
        bool ok = false;
        model::Image image;
    };
    std::vector<PictureFile> pictures;
    u32 next_picture_key = 1;
    u32 framed_doc = 0; // the document the camera was last fitted to (fitted once, on first sight)
    // The voxel world instead of the active model (view.world). It has a camera of its own.
    bool world = false;
    bool world_framed = false;         // its camera was fitted once
    render::OrbitCamera hidden_camera; // of what is not shown now: the model or the world
    f32 tick_part = 1;                 // how far the time is from the last but one tick to the last one
    bool cut = false;                  // only voxels below cut_y
    i32 cut_y = 0;
    bool fly = false;      // the camera turns around itself and moves with WASD, Q, E
    f32 fly_speed = 24.0f; // voxels per second
    // The camera hangs behind the eye of an entity with core:look (its transform, body and look).
    u64 follow = 0; // VfEntity
    f32 follow_distance = 4.0f;
    VfLook follow_before{};     // at the start of the tick, for a smooth picture
    f32 follow_fov = 60.0f;     // degrees, vertical
    f32 bob = 0;                // 0..1: how much the first person sways while walking
    f32 walked = 0, stride = 0; // metres on the ground; 0..1: standing to walking
    f32 walked_before = 0, stride_before = 0;
    f32 shake = 0, shake_before = 0; // core:shake of the followed entity
    bool first_person = false;       // set with every scene: the camera is in the head of `follow`
    f32 eye_yaw = 0, eye_pitch = 0;  // of that picture, degrees
    u64 input_ns = 0;                // of the last viewport_input
    // The 3D view inside the window (pixels): the whole window, or the central area of the editor
    // panels (set every frame by the editor). w = 0: not known yet (headless: kHeadless* size).
    i32 rect_x = 0, rect_y = 0;
    u32 rect_w = 0, rect_h = 0;
};

// The clip runs from the shown frame; stopping keeps the frame it got to.
void viewport_play(VfEngine& e, bool play);
bool viewport_shows(const VfEngine& e, u32 part); // not hidden by Local view

// Mouse and keys of the window -> camera (Blender: MMB orbit, Shift+MMB pan, Ctrl+MMB or wheel
// zoom, Alt+LMB as MMB; numpad 1/3/7 views, Ctrl for the opposite side, 5 perspective/ortho,
// Home and numpad . fit the model). Showing the world also: Tab free flight (right button held
// looks around, WASD, Q, E move, the wheel changes the speed), PageUp and PageDown move the height
// cut (Shift: by 8), End turns it off.
void viewport_input(VfEngine& e, const platform::WindowEvents& ev, f32 viewport_height);
// The scene for the renderer: the active model with the view state. Fits the camera to a model
// seen for the first time.
// `evaluate`: bring the results of modifiers up to date first; the window's own frames pass false
// (VfEngine::modifiers does it in the background).
render::Scene viewport_scene(VfEngine& e, bool evaluate = true);
// Start of a tick: keeps where the followed entity looks and how far it walked.
void viewport_follow_tick(VfEngine& e);
// The camera stands at the eye (view.world distance 0), not behind it.
bool viewport_in_head(const VfEngine& e);
// Fits the camera to the active model's visible voxels (or the origin if it is empty).
void viewport_frame_model(VfEngine& e);

// Shows the world or the active model; each keeps its camera.
void viewport_show_world(VfEngine& e, bool world);
// Free flight on or off; the picture does not jump.
void viewport_set_fly(VfEngine& e, bool fly);
// The first voxel of the world on a ray that the height cut leaves.
bool viewport_pick_world(const VfEngine& e, render::Vec3 origin, render::Vec3 direction,
                         world::VoxelRayHit* hit);

// The nearest visible voxel on a ray (model coordinates), honouring hidden parts and the clip box.
struct ViewportHit {
    bool hit = false;
    IVec3 voxel{};  // at rest, whatever the pose
    IVec3 normal{}; // face entered; voxel + normal is where a new voxel goes
    u16 value = 0;
    f32 t = 0;
    const model::Part* part = nullptr;
};

// The visible parts of a model: at rest (pose nullptr), or posed at a frame of the clip.
void model_instances(const model::Model& m, const model::Pose* pose, const model::Clip* clip, f32 frame,
                     std::vector<render::PartInstance>* out);

// The size of the 3D view: the editor's view rectangle, the window, or 1280x720 headless.
void viewport_size(const VfEngine& e, u32* width, u32* height);
// The ray through pixel (px, py) of a width x height view with the current camera (top-left origin).
void viewport_ray(const VfEngine& e, f32 px, f32 py, u32 width, u32 height, render::Vec3* origin,
                  render::Vec3* direction);
// only_part != 0: hits only that part (the edit tools work on the active part). source_part: this
// part is hit in its source voxels, not in the result of its modifiers (edits change the source).
ViewportHit viewport_pick(const VfEngine& e, render::Vec3 origin, render::Vec3 direction, u32 only_part = 0,
                          u32 source_part = 0);
// World (model voxel) positions -> pixels of a width x height view with the current camera
// (top-left origin). project() fails for points behind the camera.
struct ViewProjector {
    render::Mat4 view_proj;
    f32 width = 1, height = 1;
    bool project(render::Vec3 p, f32* x, f32* y) const;
};
ViewProjector viewport_projector(const VfEngine& e, u32 width, u32 height);

} // namespace vf
