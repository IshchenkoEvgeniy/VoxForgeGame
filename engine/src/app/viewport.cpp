#include "app/viewport.h"

#include "app/engine.h"
#include "app/physics.h"
#include "app/stand.h"
#include "core/log.h"
#include "model/evaluate.h"
#include "platform/platform.h"
#include "platform/window.h"
#include "render/renderer.h"
#include "voxel/raycast.h"

namespace vf {
namespace {
constexpr u32 kHeadlessWidth = 1280, kHeadlessHeight = 720; // view size without a window
}

namespace {

// The world: what the first source of interest looks at, or all loaded chunks.
void frame_world(VfEngine& e) {
    render::OrbitCamera& cam = e.view.camera;
    const std::vector<worldgen::Interest> sources = e.voxels.streamer.sources();
    if (!sources.empty()) {
        const IVec3 p = sources[0].pos;
        cam.target = {static_cast<f32>(p.x), static_cast<f32>(p.y), static_cast<f32>(p.z)};
        cam.distance = std::clamp(static_cast<f32>(sources[0].radius) * 32.0f, 48.0f, 160.0f);
        return;
    }
    IBox b = IBox::none();
    for (const world::ChunkHandle h : e.voxels.world.sorted_chunks()) {
        const IVec3 c = e.voxels.world.resolve(h)->coord();
        b.min = min3(b.min, c);
        b.max = max3(b.max, c);
    }
    if (b.empty()) {
        cam.frame({-32, 0, -32}, {32, 32, 32});
        return;
    }
    cam.frame(
        {static_cast<f32>(b.min.x) * 32, static_cast<f32>(b.min.y) * 32, static_cast<f32>(b.min.z) * 32},
        {static_cast<f32>(b.max.x + 1) * 32, static_cast<f32>(b.max.y + 1) * 32,
         static_cast<f32>(b.max.z + 1) * 32});
}

void fly(VfEngine& e, const platform::WindowEvents& ev, f32 dt) {
    render::OrbitCamera& cam = e.view.camera;
    const render::Vec3 eye = cam.eye();
    if (ev.right || ev.middle) {
        cam.orbit(ev.mouse_dx * 0.5f, ev.mouse_dy * 0.5f);
    }
    if (ev.wheel != 0) {
        e.view.fly_speed = std::clamp(e.view.fly_speed * std::pow(1.2f, ev.wheel), 1.0f, 1000.0f);
    }
    const render::Vec3 f = cam.forward();
    const render::Vec3 right{std::cos(cam.yaw), 0, -std::sin(cam.yaw)};
    const f32 step = e.view.fly_speed * dt * (ev.shift ? 4.0f : 1.0f);
    const render::Vec3 to = eye + right * (static_cast<f32>(ev.move_x) * step) +
                            render::Vec3{0, static_cast<f32>(ev.move_y) * step, 0} -
                            f * (static_cast<f32>(ev.move_z) * step);
    cam.target = to + f * cam.distance;
}

} // namespace

void viewport_show_world(VfEngine& e, bool world) {
    if (e.view.world != world) {
        std::swap(e.view.camera, e.view.hidden_camera);
        e.view.world = world;
    }
}

void viewport_set_fly(VfEngine& e, bool on) {
    if (e.view.fly == on) {
        return;
    }
    render::OrbitCamera& cam = e.view.camera;
    const render::Vec3 eye = cam.eye();
    cam.distance = on ? 2.0f : 48.0f; // orbiting goes on around a point ahead
    cam.target = eye + cam.forward() * cam.distance;
    cam.ortho = cam.ortho && !on;
    e.view.fly = on;
}

bool viewport_pick_world(const VfEngine& e, render::Vec3 origin, render::Vec3 dir, world::VoxelRayHit* hit) {
    f64 o[3] = {static_cast<f64>(origin.x), static_cast<f64>(origin.y), static_cast<f64>(origin.z)};
    const render::Vec3 n = render::normalize(dir);
    const f64 d[3] = {static_cast<f64>(n.x), static_cast<f64>(n.y), static_cast<f64>(n.z)};
    f64 skipped = 0, reach = 4096;
    bool lid = false;
    if (e.view.cut) {
        const f64 top = static_cast<f64>(e.view.cut_y);
        if (o[1] >= top) {
            if (d[1] >= 0) {
                return false;
            }
            skipped = (top - o[1]) / d[1] + 1e-4; // start just below the cut
            for (usize i = 0; i < 3; ++i) {
                o[i] += d[i] * skipped;
            }
            lid = true;
        } else if (d[1] > 0) {
            reach = std::min(reach, (top - o[1]) / d[1] - 1e-4);
        }
    }
    constexpr f64 kLimit = static_cast<f64>(voxel::kCoordLimit - 1);
    if (std::any_of(o, o + 3, [](f64 v) { return !(std::abs(v) < kLimit); }) ||
        !world::raycast(e.voxels.world, e.voxels.registry, o, d, reach, hit)) {
        return false;
    }
    hit->distance += skipped;
    if (lid && hit->face == 6) {
        hit->face = 2; // through the lid: from above
    }
    return true;
}

void viewport_frame_model(VfEngine& e) {
    if (e.view.world) {
        frame_world(e);
        return;
    }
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
    const u64 now = platform::now_ns();
    const f32 dt = std::min(0.1f, static_cast<f32>(static_cast<f64>(now - e.view.input_ns) / 1e9));
    e.view.input_ns = now;
    if (e.view.world) {
        for (u32 i = 0; i < ev.key_count; ++i) {
            const platform::KeyPress k = ev.keys[i];
            const i32 step = (k.mods & platform::kModShift) != 0 ? 8 : 1;
            if (k.key == platform::Key::Tab) {
                viewport_set_fly(e, !e.view.fly);
            } else if (k.key == platform::Key::PageUp || k.key == platform::Key::PageDown) {
                if (!e.view.cut) { // starts where the camera looks
                    e.view.cut = true;
                    e.view.cut_y = static_cast<i32>(std::floor(e.view.fly ? cam.eye().y : cam.target.y)) + 1;
                } else {
                    e.view.cut_y += k.key == platform::Key::PageUp ? step : -step;
                }
            } else if (k.key == platform::Key::End) {
                e.view.cut = false;
            }
        }
        if (e.view.fly) {
            fly(e, ev, dt);
            return;
        }
    }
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

bool viewport_shows(const VfEngine& e, u32 part) {
    return e.view.local.empty() ||
           std::find(e.view.local.begin(), e.view.local.end(), part) != e.view.local.end();
}

void model_instances(const model::Model& m, const model::Pose* pose, const model::Clip* clip, f32 frame,
                     std::vector<render::PartInstance>* out) {
    std::vector<model::Affine> bones;
    if (pose) {
        model::bone_matrices(m.rig, *pose, &bones);
    }
    for (const model::Part& p : m.parts) {
        if (!model::part_visible(p, clip, frame)) {
            continue;
        }
        render::PartInstance in;
        in.part = p.id;
        const u32 bone = pose ? model::part_bone(m, p) : 0;
        for (usize i = 0; bone != 0 && i < bones.size(); ++i) {
            if (m.rig.bones[i].id == bone) {
                in.transform = bones[i];
            }
        }
        if (!p.placed.identity()) {
            in.transform = in.transform * p.placed;
        }
        out->push_back(in);
    }
}

void viewport_play(VfEngine& e, bool play) {
    const model::Document* d = e.models.active();
    const model::Clip* c = d ? d->model.rig.find_clip(d->clip) : nullptr;
    e.view.playing = play && c;
    if (e.view.playing) {
        e.view.play_ns = platform::now_ns();
        const bool ended = c->loop == model::Loop::Once && d->frame >= static_cast<f32>(c->length);
        e.view.play_from = ended ? 0.0 : static_cast<f64>(d->frame) / static_cast<f64>(c->fps);
    }
}

namespace {

// The shown clip advances with real time.
void advance_clip(VfEngine& e, model::Document& d) {
    const model::Clip* c = d.model.rig.find_clip(d.clip);
    if (!c) {
        e.view.playing = false;
        return;
    }
    const f64 t = e.view.play_from + static_cast<f64>(platform::now_ns() - e.view.play_ns) / 1e9;
    model::show_clip(d, d.clip, model::clip_frame(*c, t));
    if (c->loop == model::Loop::Once && d.frame >= static_cast<f32>(c->length)) {
        e.view.playing = false;
    }
}

// What the viewport shows of one frame of the clip.
void add_instances(const VfEngine& e, const model::Document& d, const model::Pose& pose, f32 frame,
                   const f32* ghost, std::vector<render::PartInstance>* out) {
    const usize first = out->size();
    model_instances(d.model, e.view.pose ? &pose : nullptr,
                    e.view.pose ? d.model.rig.find_clip(d.clip) : nullptr, frame, out);
    out->erase(std::remove_if(out->begin() + static_cast<std::ptrdiff_t>(first), out->end(),
                              [&](const render::PartInstance& in) { return !viewport_shows(e, in.part); }),
               out->end());
    for (usize i = first; ghost && i < out->size(); ++i) {
        (*out)[i].ghost = true;
        std::copy(ghost, ghost + 4, (*out)[i].tint);
    }
}

void add_ghosts(const VfEngine& e, const model::Document& d, std::vector<render::PartInstance>* out) {
    const model::Clip* c = d.model.rig.find_clip(d.clip);
    if (!c || !e.view.pose || e.view.playing) {
        return;
    }
    for (const i32 side : {-1, 1}) {
        const i32 count = side < 0 ? e.view.onion_before : e.view.onion_after;
        for (i32 k = count; k >= 1; --k) { // far ones first
            f32 frame = d.frame + static_cast<f32>(side * k * e.view.onion_step);
            const f32 len = static_cast<f32>(c->length);
            if (c->loop == model::Loop::Loop) {
                frame = frame - std::floor(frame / len) * len;
            } else if (frame < 0 || frame > len) {
                continue;
            }
            model::Pose pose;
            model::apply_clip(*c, frame, &pose);
            const f32 a = 0.35f * static_cast<f32>(count - k + 1) / static_cast<f32>(count);
            const f32 tint[4] = {side < 0 ? 0.95f : 0.3f, side < 0 ? 0.4f : 0.85f, side < 0 ? 0.35f : 0.45f,
                                 a};
            add_instances(e, d, pose, frame, tint, out);
        }
    }
}

void add_pictures(VfEngine& e, const model::Document& d, render::Scene* s) {
    constexpr i32 kMaxSide = 1024;
    std::vector<ViewState::PictureFile>& files = e.view.pictures;
    // Pictures of a closed model or a changed path are read again when shown next time.
    std::erase_if(files, [&](const ViewState::PictureFile& f) {
        return f.doc != d.id || std::none_of(d.model.references.begin(), d.model.references.end(),
                                             [&](const model::Reference& r) { return r.path == f.path; });
    });
    for (const model::Reference& r : d.model.references) {
        if (std::any_of(files.begin(), files.end(),
                        [&](const ViewState::PictureFile& f) { return f.path == r.path; })) {
            continue;
        }
        ViewState::PictureFile f;
        f.key = e.view.next_picture_key++;
        f.doc = d.id;
        f.path = r.path;
        std::string error;
        f.ok = model::load_image(r.path, &f.image, &error);
        if (!f.ok) {
            VF_WARN("view", "reference '{}': {}", r.name, error); // once: the entry stays
        } else if (const i32 side = std::max(f.image.width, f.image.height); side > kMaxSide) {
            f.image = model::resize_image(f.image, std::max(1, f.image.width * kMaxSide / side),
                                          std::max(1, f.image.height * kMaxSide / side));
        }
        files.push_back(std::move(f));
    }
    for (const model::Reference& r : d.model.references) {
        for (const ViewState::PictureFile& f : files) {
            if (!f.ok || !r.visible || f.path != r.path) {
                continue;
            }
            // As seen from +X, +Y (top) or +Z (front).
            constexpr f32 kRight[3][3] = {{0, 0, -1}, {1, 0, 0}, {1, 0, 0}};
            constexpr f32 kDown[3][3] = {{0, -1, 0}, {0, 0, 1}, {0, -1, 0}};
            const f32 h = r.width * static_cast<f32>(f.image.height) / static_cast<f32>(f.image.width);
            render::Picture p;
            p.key = f.key;
            p.image = &f.image;
            p.opacity = r.opacity;
            for (usize i = 0; i < 3; ++i) {
                p.right[i] = kRight[r.axis][i] * r.width * (r.flip ? -1.0f : 1.0f);
                p.down[i] = kDown[r.axis][i] * h;
                p.corner[i] = r.center[i] - (p.right[i] + p.down[i]) * 0.5f;
            }
            s->pictures.push_back(p);
        }
    }
}

} // namespace

ViewportHit viewport_pick(const VfEngine& e, render::Vec3 origin, render::Vec3 dir, u32 only_part,
                          u32 source_part) {
    ViewportHit best;
    const model::Document* d = e.models.active();
    if (!d) {
        return best;
    }
    std::vector<render::PartInstance> shown;
    add_instances(e, *d, d->pose, d->frame, nullptr, &shown);
    for (const render::PartInstance& in : shown) {
        const model::Part& part = *d->model.find_part(in.part);
        if (only_part != 0 && part.id != only_part) {
            continue;
        }
        // The ray goes into the part's own space; t stays the same along it.
        const model::Affine inv = in.transform.identity() ? in.transform : model::inverse(in.transform);
        const model::Vec3 po = inv.point({origin.x, origin.y, origin.z}),
                          pd = inv.vector({dir.x, dir.y, dir.z});
        const f32 o[3] = {po[0] - static_cast<f32>(part.offset.x), po[1] - static_cast<f32>(part.offset.y),
                          po[2] - static_cast<f32>(part.offset.z)};
        const f32 dv[3] = {pd[0], pd[1], pd[2]};
        IBox clip;
        if (e.view.clip) {
            clip = {e.view.clip_box.min - part.offset, e.view.clip_box.max - part.offset};
        }
        voxel::RayHit hit;
        const bool found = voxel::raycast(part.id == source_part ? part.volume : part.shown(), o, dv, 1e7f,
                                          e.view.clip ? &clip : nullptr, &hit);
        // Along the normalised ray: back to model units if the bone scales the part.
        const f32 len = std::sqrt(pd[0] * pd[0] + pd[1] * pd[1] + pd[2] * pd[2]);
        const f32 t = found ? hit.t * render::length(dir) / len : 0.0f;
        if (found && (!best.hit || t < best.t)) {
            best.hit = true;
            best.voxel = hit.voxel + part.offset;
            best.normal = hit.normal;
            best.value = hit.value;
            best.t = t;
            best.part = &part;
        }
    }
    return best;
}

constexpr f32 kHeadRoom = 0.7f; // metres: nearer than this behind the eye one would see the head from within

bool viewport_in_head(const VfEngine& e) {
    return e.view.follow != 0 && e.view.follow_distance < kHeadRoom;
}

void viewport_follow_tick(VfEngine& e) {
    ViewState& v = e.view;
    const EntityRuntime& r = e.entities;
    v.walked_before = v.walked;
    v.stride_before = v.stride;
    v.shake_before = v.shake;
    v.shake = 0;
    if (v.follow == 0 || !e.world.alive(v.follow)) {
        return;
    }
    const auto get = [&](VfComponentId c) { return e.world.get(v.follow, *e.world.component(c)); };
    if (const auto* l = static_cast<const VfLook*>(get(r.look))) {
        v.follow_before = *l;
    }
    if (const auto* s = static_cast<const VfShake*>(get(r.shake)); s && std::isfinite(s->amount)) {
        v.shake = std::clamp(s->amount, 0.0f, 1.0f);
    }
    const auto* t = static_cast<const VfTransform*>(get(r.transform));
    const auto* before = static_cast<const VfTransform*>(get(r.previous)); // same layout as core:previous
    const auto* body = static_cast<const VfBody*>(get(r.body));
    f32 way = 0;
    if (t && before && body && (body->flags & VF_BODY_GROUND) != 0) {
        way = static_cast<f32>(std::hypot(t->pos.x - before->pos.x, t->pos.z - before->pos.z));
        way = way < 1 ? way : 0.0f; // further than that nobody walks in a tick
    }
    constexpr f32 kFullSpeed = 4.0f, kEase = 6.0f;
    const f32 wanted = e.dt > 0 ? std::min(1.0f, way / e.dt / kFullSpeed) : 0.0f;
    v.stride += std::clamp(wanted - v.stride, -kEase * e.dt, kEase * e.dt);
    v.walked += way;
}

namespace {

void aim(render::OrbitCamera* cam, const VfDVec3& at) {
    cam->target = {static_cast<f32>(at.x), static_cast<f32>(at.y), static_cast<f32>(at.z)};
    cam->fine = {static_cast<f32>(at.x - static_cast<f64>(cam->target.x)),
                 static_cast<f32>(at.y - static_cast<f64>(cam->target.y)),
                 static_cast<f32>(at.z - static_cast<f64>(cam->target.z))};
}

// Behind the eye of the followed entity, as far as the blocks let it.
void follow_entity(VfEngine& e) {
    const EntityRuntime& r = e.entities;
    const VfEntity id = e.view.follow;
    if (id == 0 || r.transform == 0) {
        return;
    }
    const auto get = [&](VfComponentId c) { return e.world.get(id, *e.world.component(c)); };
    const bool alive = e.world.alive(id);
    const auto* t = alive ? static_cast<const VfTransform*>(get(r.transform)) : nullptr;
    const auto* l = alive ? static_cast<const VfLook*>(get(r.look)) : nullptr;
    e.view.first_person = false;
    if (!t || !l) {
        e.view.follow = 0;
        e.view.camera.fov_y = render::OrbitCamera{}.fov_y;
        return;
    }
    const auto* before = static_cast<const VfTransform*>(get(r.previous)); // same layout as core:previous
    const VfTransform& from = before ? *before : *t;
    const f32 part = e.view.tick_part;
    const f64 k = static_cast<f64>(part);
    const VfLook& was = e.view.follow_before;
    const f32 turn = std::remainder(l->yaw - was.yaw, 360.0f);
    f32 yaw = was.yaw + turn * part, pitch = was.pitch + (l->pitch - was.pitch) * part;
    if (const f32 shake = e.view.shake_before + (e.view.shake - e.view.shake_before) * part; shake > 0) {
        // Two sines that do not meet again: no direction is preferred, and a pause stands still.
        constexpr f32 kDegrees = 2.2f;
        const f64 s = std::fmod((static_cast<f64>(e.tick) + k) * static_cast<f64>(e.dt), 3600.0);
        yaw += kDegrees * shake * static_cast<f32>(std::sin(s * 71) * 0.6 + std::sin(s * 113 + 1) * 0.4);
        pitch += kDegrees * shake * static_cast<f32>(std::sin(s * 83 + 2) * 0.6 + std::sin(s * 127) * 0.4);
    }
    VfDVec3 eye{from.pos.x + (t->pos.x - from.pos.x) * k,
                from.pos.y + (t->pos.y - from.pos.y) * k +
                    static_cast<f64>(was.eye + (l->eye - was.eye) * part),
                from.pos.z + (t->pos.z - from.pos.z) * k};
    constexpr f32 kRadians = 3.14159265f / 180.0f, kWall = 0.2f, kNearest = 0.05f;
    render::OrbitCamera& cam = e.view.camera;
    cam.ortho = false;
    cam.yaw = yaw * kRadians + 3.14159265f;
    cam.pitch = -pitch * kRadians;
    cam.fov_y = e.view.follow_fov * kRadians;
    const VfVec3 ahead = look_direction(yaw, pitch), up = look_direction(yaw, pitch + 90);
    const VfVec3 right{-std::cos(yaw * kRadians), 0, std::sin(yaw * kRadians)};
    if (viewport_in_head(e)) {
        e.view.first_person = true;
        e.view.eye_yaw = yaw;
        e.view.eye_pitch = pitch;
        constexpr f32 kStep = 1.5f; // metres from one foot to the other
        const f32 way = e.view.walked_before + (e.view.walked - e.view.walked_before) * part;
        const f32 much = e.view.bob * (e.view.stride_before + (e.view.stride - e.view.stride_before) * part);
        const f32 phase = std::fmod(way, 2 * kStep) / kStep * 3.14159265f;
        const f64 side = static_cast<f64>(0.03f * much * std::sin(phase));
        eye.x += static_cast<f64>(right.x) * side;
        eye.y -= static_cast<f64>(0.025f * much * (1 - std::cos(2 * phase)));
        eye.z += static_cast<f64>(right.z) * side;
        cam.distance = kNearest;
        aim(&cam, {eye.x + static_cast<f64>(ahead.x * kNearest), eye.y + static_cast<f64>(ahead.y * kNearest),
                   eye.z + static_cast<f64>(ahead.z * kNearest)});
        return;
    }
    f32 distance = e.view.follow_distance;
    if (std::abs(eye.x) < static_cast<f64>(voxel::kCoordLimit) &&
        std::abs(eye.y) < static_cast<f64>(voxel::kCoordLimit) &&
        std::abs(eye.z) < static_cast<f64>(voxel::kCoordLimit)) {
        // To the camera and to four corners around it: past the edge of a block one would see into it.
        const f32 full = distance;
        constexpr f32 kCorners[5][2] = {{0, 0}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
        for (const f32* c : kCorners) {
            const f32 x = c[0] * kWall, y = c[1] * kWall;
            const VfVec3 to{right.x * x + up.x * y - ahead.x * full, up.y * y - ahead.y * full,
                            right.z * x + up.z * y - ahead.z * full};
            const f32 length = std::sqrt(to.x * to.x + to.y * to.y + to.z * to.z);
            const VfRayQuery q{eye, to, length * (full + kWall) / full, 0, VF_RAY_BLOCKS, 0};
            VfRayHit hit;
            if (cast_ray(e, q, &hit)) {
                distance = std::min(distance, std::max(hit.distance * full / length - kWall, kNearest));
            }
        }
    }
    cam.distance = distance;
    aim(&cam, eye);
}

} // namespace

render::Scene viewport_scene(VfEngine& e, bool evaluate) {
    render::Scene s;
    if (e.view.world) {
        e.view.camera.fine = {};
        follow_entity(e);
        if (!e.view.world_framed && e.voxels.world.chunk_count() != 0) {
            e.view.world_framed = true;
            e.view.camera.set_view(render::OrbitCamera::View::ThreeQuarter, false);
            frame_world(e);
        }
        s.camera = e.view.camera;
        s.world.world = &e.voxels.world;
        s.world.registry = &e.voxels.registry;
        s.world.blocks = &e.voxels.blocks;
        s.world.epoch = e.packs.epoch == 0 ? 0 : 0x8000'0000u + e.packs.epoch; // the stands count from 1
        s.world.background = true; // a reload of the content waits for the jobs
        s.world.cut = e.view.cut;
        s.world.cut_y = e.view.cut_y;
        if (e.view.follow != 0) {
            loaded_reach(e, e.view.follow, s.world.fog_end);
            const auto* mark = e.world.alive(e.view.follow)
                                   ? static_cast<const VfMark*>(
                                         e.world.get(e.view.follow, *e.world.component(e.entities.mark)))
                                   : nullptr;
            if (mark && mark->on != 0) {
                s.world.mark = true;
                s.world.mark_at = {mark->voxel.x, mark->voxel.y, mark->voxel.z};
                s.world.cracks = mark->cracks;
            }
        }
        s.world.seconds =
            (static_cast<f64>(e.tick) + static_cast<f64>(e.view.tick_part)) * static_cast<f64>(e.dt);
        if (const VfDay* day = day_of(e); day && day->on != 0) {
            const f64 since = static_cast<f64>(e.view.tick_part) * static_cast<f64>(e.dt); // of the last tick
            const SunPlace sun =
                sun_at(std::fmod(day->hour + 24 * since / static_cast<f64>(day->length), 24));
            s.world.clock = true;
            s.world.to_sun = {sun.x, sun.y, sun.z};
        }
        const render::Vec3 eye = s.camera.eye();
        const IVec3 in{static_cast<i32>(std::floor(eye.x)), static_cast<i32>(std::floor(eye.y)),
                       static_cast<i32>(std::floor(eye.z))};
        const world::VoxelRegistry& types = e.voxels.registry;
        u32 around = 0, above = 0;
        if (e.voxels.world.get(in, world::kBlocks, &around) &&
            (types.flags(static_cast<world::VoxelState>(around)) & world::kVoxelFluid) != 0) {
            (void)e.voxels.world.get(in + IVec3{0, 1, 0}, world::kBlocks, &above);
            const bool covered = &types.type_of(static_cast<world::VoxelState>(above)) ==
                                 &types.type_of(static_cast<world::VoxelState>(around));
            if (eye.y - std::floor(eye.y) < world::fluid_height(types, around, covered)) {
                s.world.eye_in = around;
            }
        }
        const PictureSettings picture = e.graphics.record.safe ? safe_picture(e.picture) : e.picture;
        s.world.plants = picture.plants;
        s.world.leaves = picture.leaves;
        s.world.shadows = picture.shadows;
        if (const worldgen::Terrain* t = e.voxels.streamer.terrain(); t && picture.far > 0) {
            s.world.far_distance = picture.far;
            s.world.far = {t, e.voxels.streamer.seed(),
                           [](const void* land, u64 seed, i32 x, i32 z, i32 step, i32 side,
                              world::FarCell* out, std::vector<world::FarTree>* trees) {
                               worldgen::sample_far(*static_cast<const worldgen::Terrain*>(land), seed, x, z,
                                                    step, side, out, trees);
                           },
                           [](const void* land, u64 seed, i32 x, i32 z) {
                               return worldgen::terrain_height(*static_cast<const worldgen::Terrain*>(land),
                                                               seed, x, z);
                           }};
        }
        s.grid = false;
        s.ao = e.view.ao;
        s.light = e.view.light;
        s.light.shading = render::Shading::Solid; // the world has its own light
        s.rect_x = e.view.rect_x;
        s.rect_y = e.view.rect_y;
        s.rect_w = e.view.rect_w;
        s.rect_h = e.view.rect_h;
        show_entities(e, &s);
        show_particles(e, &s.particles);
        show_weather(e, &s.air);
        show_lights(e, &s.air);
        return s;
    }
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
    if (d) {
        if (e.view.playing) {
            advance_clip(e, *d);
        }
        std::erase_if(e.view.local, [&](u32 id) { return !d->model.find_part(id); });
        add_instances(e, *d, d->pose, d->frame, nullptr, &s.instances);
        add_ghosts(e, *d, &s.instances);
        add_pictures(e, *d, &s);
    }
    s.camera = e.view.camera;
    s.model = d ? &d->model : nullptr;
    s.doc = d ? d->id : 0;
    s.grid = e.view.grid;
    s.ao = e.view.ao;
    s.xray = e.view.xray;
    s.light = e.view.light;
    s.clip = e.view.clip;
    s.clip_min = e.view.clip_box.min;
    s.clip_max = e.view.clip_box.max;
    s.rect_x = e.view.rect_x;
    s.rect_y = e.view.rect_y;
    s.rect_w = e.view.rect_w;
    s.rect_h = e.view.rect_h;
    if (d && e.view.selection && !e.view.pose && d->selection.count() > 0) {
        const model::Part* part = d->model.find_part(d->selection.part);
        if (part && part->visible && viewport_shows(e, part->id)) {
            s.selection = &d->selection.mask;
            s.selection_offset = part->offset;
            s.selection_key = (d->id << 16) ^ part->id;
        }
    }
    apply_game_look(e, &s);
    return s;
}

} // namespace vf
