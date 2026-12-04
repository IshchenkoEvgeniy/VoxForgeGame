#include "app/viewport.h"

#include "app/engine.h"
#include "platform/window.h"
#include "render/renderer.h"

namespace vf {

void viewport_frame_model(VfEngine& e) {
    render::OrbitCamera& cam = e.view.camera;
    const model::Document* d = e.models.active();
    const IBox b = d ? d->model.bounds() : IBox::none();
    if (b.empty()) {
        cam.frame({-8, 0, -8}, {8, 16, 8});
        return;
    }
    cam.frame({static_cast<f32>(b.min.x), static_cast<f32>(b.min.y), static_cast<f32>(b.min.z)},
              {static_cast<f32>(b.max.x + 1), static_cast<f32>(b.max.y + 1), static_cast<f32>(b.max.z + 1)});
}

void viewport_input(VfEngine& e, const platform::WindowEvents& ev, f32 viewport_height) {
    render::OrbitCamera& cam = e.view.camera;
    const bool drag = ev.middle || (ev.alt && ev.left); // Alt+LMB emulates the middle button
    if (drag && (ev.mouse_dx != 0 || ev.mouse_dy != 0)) {
        if (ev.shift) {
            cam.pan(ev.mouse_dx, ev.mouse_dy, viewport_height);
        } else if (ev.ctrl) {
            cam.zoom(-ev.mouse_dy * 0.05f);
        } else {
            cam.orbit(ev.mouse_dx, ev.mouse_dy);
        }
    }
    if (ev.wheel != 0) {
        cam.zoom(ev.wheel);
    }
    for (u32 i = 0; i < ev.key_count; ++i) {
        switch (ev.keys[i]) {
        case platform::Key::Num1:
            cam.set_view(render::OrbitCamera::View::Front, ev.ctrl);
            break;
        case platform::Key::Num3:
            cam.set_view(render::OrbitCamera::View::Right, ev.ctrl);
            break;
        case platform::Key::Num7:
            cam.set_view(render::OrbitCamera::View::Top, ev.ctrl);
            break;
        case platform::Key::Num5:
            cam.ortho = !cam.ortho;
            break;
        case platform::Key::NumPeriod:
        case platform::Key::Home:
            viewport_frame_model(e);
            break;
        }
    }
}

render::Scene viewport_scene(VfEngine& e) {
    render::Scene s;
    model::Document* d = e.models.active();
    if (d && e.view.framed_doc != d->id) {
        viewport_frame_model(e);
        if (!d->model.bounds().empty()) { // an empty model is fitted again once it has voxels
            e.view.framed_doc = d->id;
        }
    }
    s.camera = e.view.camera;
    s.model = d ? &d->model : nullptr;
    s.doc = d ? d->id : 0;
    s.grid = e.view.grid;
    s.ao = e.view.ao;
    s.clip = e.view.clip;
    s.clip_min = e.view.clip_box.min;
    s.clip_max = e.view.clip_box.max;
    return s;
}

} // namespace vf
