#include "app/viewport.h"

#include "app/engine.h"
#include "model/evaluate.h"
#include "platform/window.h"
#include "render/renderer.h"
#include "voxel/raycast.h"

namespace vf {
namespace {
constexpr u32 kHeadlessWidth = 1280, kHeadlessHeight = 720; // view size without a window
}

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
        const platform::KeyPress k = ev.keys[i];
        const bool ctrl = (k.mods & platform::kModCtrl) != 0;
        switch (k.key) { // the top-row digits stand in for the numpad on laptops
        case platform::Key::Kp1:
        case platform::Key::D1:
            cam.set_view(render::OrbitCamera::View::Front, ctrl);
            break;
        case platform::Key::Kp3:
        case platform::Key::D3:
            cam.set_view(render::OrbitCamera::View::Right, ctrl);
            break;
        case platform::Key::Kp7:
        case platform::Key::D7:
            cam.set_view(render::OrbitCamera::View::Top, ctrl);
            break;
        case platform::Key::Kp5:
        case platform::Key::D5:
            cam.ortho = !cam.ortho;
            break;
        case platform::Key::KpPeriod:
        case platform::Key::Home:
            viewport_frame_model(e);
            break;
        default:
            break;
        }
    }
}

void viewport_size(const VfEngine& e, u32* w, u32* h) {
    if (e.view.rect_w > 0 && e.view.rect_h > 0) {
        *w = e.view.rect_w;
        *h = e.view.rect_h;
    } else if (e.window && e.renderer && e.renderer->width() != 0) {
        *w = e.renderer->width();
        *h = e.renderer->height();
    } else {
        *w = kHeadlessWidth;
        *h = kHeadlessHeight;
    }
}

void viewport_ray(const VfEngine& e, f32 px, f32 py, u32 w, u32 h, render::Vec3* origin, render::Vec3* dir) {
    const render::Mat4 inv = render::inverse(
        e.view.camera.view_projection(static_cast<f32>(w) / static_cast<f32>(std::max(1u, h))));
    const f32 nx = px / static_cast<f32>(w) * 2.0f - 1.0f;
    const f32 ny = py / static_cast<f32>(h) * 2.0f - 1.0f;
    const render::Vec4 a = inv * render::Vec4{nx, ny, 1.0f, 1.0f}; // near (reversed Z)
    const render::Vec4 b = inv * render::Vec4{nx, ny, 0.0f, 1.0f}; // far
    *origin = {a.x / a.w, a.y / a.w, a.z / a.w};
    *dir = render::Vec3{b.x / b.w, b.y / b.w, b.z / b.w} - *origin;
}

ViewProjector viewport_projector(const VfEngine& e, u32 w, u32 h) {
    ViewProjector p;
    p.width = static_cast<f32>(std::max(1u, w));
    p.height = static_cast<f32>(std::max(1u, h));
    p.view_proj = e.view.camera.view_projection(p.width / p.height);
    return p;
}

bool ViewProjector::project(render::Vec3 p, f32* x, f32* y) const {
    const render::Vec4 c = view_proj * render::Vec4{p.x, p.y, p.z, 1.0f};
    if (c.w <= 1e-6f) {
        return false;
    }
    *x = (c.x / c.w + 1.0f) * 0.5f * width;
    *y = (c.y / c.w + 1.0f) * 0.5f * height;
    return true;
}

ViewportHit viewport_pick(const VfEngine& e, render::Vec3 origin, render::Vec3 dir, u32 only_part,
                          u32 source_part) {
    ViewportHit best;
    const model::Document* d = e.models.active();
    if (!d) {
        return best;
    }
    for (const model::Part& part : d->model.parts) {
        if (!part.visible || (only_part != 0 && part.id != only_part)) {
            continue;
        }
        const f32 o[3] = {origin.x - static_cast<f32>(part.offset.x),
                          origin.y - static_cast<f32>(part.offset.y),
                          origin.z - static_cast<f32>(part.offset.z)};
        const f32 dv[3] = {dir.x, dir.y, dir.z};
        IBox clip;
        if (e.view.clip) {
            clip = {e.view.clip_box.min - part.offset, e.view.clip_box.max - part.offset};
        }
        voxel::RayHit hit;
        if (voxel::raycast(part.id == source_part ? part.volume : part.shown(), o, dv, 1e7f,
                           e.view.clip ? &clip : nullptr, &hit) &&
            (!best.hit || hit.t < best.t)) {
            best.hit = true;
            best.voxel = hit.voxel + part.offset;
            best.normal = hit.normal;
            best.value = hit.value;
            best.t = hit.t;
            best.part = &part;
        }
    }
    return best;
}

render::Scene viewport_scene(VfEngine& e, bool evaluate) {
    render::Scene s;
    model::Document* d = e.models.active();
    if (d && evaluate) {
        model::evaluate(d->model, &e.jobs);
    }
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
    s.xray = e.view.xray;
    s.clip = e.view.clip;
    s.clip_min = e.view.clip_box.min;
    s.clip_max = e.view.clip_box.max;
    s.rect_x = e.view.rect_x;
    s.rect_y = e.view.rect_y;
    s.rect_w = e.view.rect_w;
    s.rect_h = e.view.rect_h;
    if (d && e.view.selection && d->selection.count() > 0) {
        const model::Part* part = d->model.find_part(d->selection.part);
        if (part && part->visible) {
            s.selection = &d->selection.mask;
            s.selection_offset = part->offset;
            s.selection_key = (d->id << 16) ^ part->id;
        }
    }
    return s;
}

} // namespace vf
