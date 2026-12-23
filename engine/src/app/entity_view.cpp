#include "app/engine.h"
#include "app/entities.h"
#include "render/renderer.h"
#include "voxel/volume.h"

#include <algorithm>
#include <cmath>

// Entities of the world for the renderer: where they are between two ticks, their poses and shadows
// (docs/architecture/05-rendering.md, "Сущности").
namespace vf {

struct EntityView {
    u32 revision = 0;
    std::vector<render::MeshSource> sources;
    std::vector<u32> palette, palette_of;
};

namespace {

using entity::EntityModel;
using model::Affine;

constexpr f32 kFarthest = 192, kShadowsTo = 64; // metres
constexpr usize kMaxDrawn = 8192;               // the nearest ones
constexpr f32 kHandScale = 0.3f;
constexpr f64 kJump = 4; // metres in a tick: not walked, appears there

const EntityView& view_of(EntityRuntime& r) {
    if (!r.view) {
        r.view = std::make_shared<EntityView>();
    }
    EntityView& v = *r.view;
    if (v.revision == r.models.revision()) {
        return v;
    }
    v = EntityView{};
    v.revision = r.models.revision();
    for (EntityModel& m : r.models.all()) {
        const u32 first = static_cast<u32>(v.palette.size() / 2);
        for (const model::PaletteEntry& c : m.model.palette) {
            v.palette.push_back(u32{c.r} | u32{c.g} << 8 | u32{c.b} << 16 | u32{c.a} << 24);
            v.palette.push_back(render::pack_material(c));
        }
        for (model::Part& p : m.model.parts) {
            render::MeshSource s;
            s.id = static_cast<u32>(v.sources.size()) + 1;
            s.volume = &p.shown();
            s.offset = p.offset;
            v.sources.push_back(s);
            v.palette_of.push_back(first);
        }
    }
    return v;
}

f32 turn_between(f32 a, f32 b, f32 t) { // the short way
    const f32 d = std::remainder(b - a, 360.0f);
    return a + d * t;
}

struct Place {
    VfDVec3 pos{};
    Affine to; // model voxels -> metres relative to pos
    bool ok = false;
};

struct Scratch {
    model::Pose pose, from;
    std::vector<Affine> bones;
};

// Reads the world only: tasks of the frame call it side by side, no tick runs meanwhile.
class Poser {
  public:
    Poser(const VfEngine& e)
        : m_e(e), m_r(e.entities), m_transform(*e.world.component(m_r.transform)),
          m_previous(*e.world.component(m_r.previous)), m_model(*e.world.component(m_r.model)),
          m_anim(*e.world.component(m_r.anim)), m_attach(*e.world.component(m_r.attach)),
          m_view_model(*e.world.component(m_r.view_model)), m_part(e.view.tick_part) {}

    VfTransform between(const VfTransform& t, const VfTransform* p) const {
        if (!p || m_part >= 1) {
            return t;
        }
        const f64 x = t.pos.x - p->pos.x, y = t.pos.y - p->pos.y, z = t.pos.z - p->pos.z;
        if (!(x * x + y * y + z * z < kJump * kJump)) {
            return t;
        }
        VfTransform o = t;
        const f64 k = static_cast<f64>(m_part);
        o.pos = {p->pos.x + x * k, p->pos.y + y * k, p->pos.z + z * k};
        o.rot = {turn_between(p->rot.x, t.rot.x, m_part), turn_between(p->rot.y, t.rot.y, m_part),
                 turn_between(p->rot.z, t.rot.z, m_part)};
        o.scale = p->scale + (t.scale - p->scale) * m_part;
        return o;
    }

    Place place(VfEntity id, Scratch* s, int depth = 0) const {
        Place out;
        const auto* a = static_cast<const VfAttach*>(m_e.world.get(id, m_attach));
        if (a && depth < 8 && m_e.world.alive(a->to)) {
            const Place holder = place(a->to, s, depth + 1);
            if (!holder.ok) {
                return out;
            }
            Affine hand;
            const EntityModel* m = model_of(a->to);
            if (const u32 bone = m ? m->bone(a->bone) : ~0u; bone != ~0u) {
                pose(a->to, *m, s);
                const model::Vec3& end = m->model.rig.bones[bone].tail;
                hand = s->bones[bone] * shifted(end[0], end[1], end[2]);
            }
            constexpr f32 k = 1.0f / entity::kMetresPerVoxel;
            const Affine grip = shifted(a->offset.x * k, a->offset.y * k, a->offset.z * k) *
                                model::rotation_matrix({a->rot.x, a->rot.y, a->rot.z}) * scaled(a->scale);
            out.pos = holder.pos;
            out.to = holder.to * hand * grip;
            out.ok = true;
            return out;
        }
        if (m_e.world.has(id, m_view_model)) {
            // Small and near instead of large and far: the same picture, but it does not reach into walls.
            const render::Vec3 eye = m_e.view.camera.eye();
            out.pos = {static_cast<f64>(eye.x), static_cast<f64>(eye.y), static_cast<f64>(eye.z)};
            out.to = model::rotation_matrix({-m_e.view.eye_pitch, m_e.view.eye_yaw, 0}) *
                     scaled(kHandScale * entity::kMetresPerVoxel);
            out.ok = m_e.view.first_person;
            return out;
        }
        const auto* t = static_cast<const VfTransform*>(m_e.world.get(id, m_transform));
        if (!t) {
            return out;
        }
        const VfTransform now = between(*t, static_cast<const VfTransform*>(m_e.world.get(id, m_previous)));
        out.pos = now.pos;
        out.to = model::rotation_matrix({now.rot.x, now.rot.y, now.rot.z}) *
                 scaled(now.scale * entity::kMetresPerVoxel);
        out.ok = true;
        return out;
    }

    const EntityModel* model_of(VfEntity id) const {
        const auto* m = static_cast<const VfModelRef*>(m_e.world.get(id, m_model));
        return m ? m_r.models.find(m->model) : nullptr;
    }

    // Matrices of the bones in s->bones. Returns the clip that decides which parts are shown.
    const model::Clip* pose(VfEntity id, const EntityModel& m, Scratch* s, f32* frame = nullptr) const {
        s->pose.bones.clear();
        const model::Clip* shown = nullptr;
        if (const auto* a = static_cast<const VfAnim*>(m_e.world.get(id, m_anim))) {
            const f32 back = (1 - m_part) * m_e.dt;
            const entity::ClipInfo* now = m.clip(a->playing);
            f32 at = 0;
            if (now) {
                f32 time = a->time - (a->finished != 0 ? 0 : back * std::max(0.0f, a->speed));
                time = time >= 0 ? time : now->repeats && a->blend >= 1 ? time + now->period : 0.0f;
                at = model::clip_frame(*now->clip, static_cast<f64>(std::max(0.0f, time)));
                model::apply_clip(*now->clip, at, &s->pose);
                shown = now->clip;
            }
            if (a->blend < 1) {
                const f32 blend = std::max(0.0f, a->fade > 0 ? a->blend - back / a->fade : a->blend);
                const entity::ClipInfo* old = m.clip(a->from);
                s->from.bones.clear();
                f32 old_at = 0;
                if (old) {
                    old_at = model::clip_frame(*old->clip, static_cast<f64>(a->from_time));
                    model::apply_clip(*old->clip, old_at, &s->from);
                }
                const f32 smooth = blend * blend * (3 - 2 * blend);
                s->pose = model::blend_pose(s->from, s->pose, smooth);
                if (blend < 0.5f) {
                    shown = old ? old->clip : nullptr;
                    at = old_at;
                }
            }
            if (frame) {
                *frame = at;
            }
        }
        model::bone_matrices(m.model.rig, s->pose, &s->bones);
        return shown;
    }

  private:
    static Affine shifted(f32 x, f32 y, f32 z) {
        Affine a;
        a.m[0][3] = x, a.m[1][3] = y, a.m[2][3] = z;
        return a;
    }
    static Affine scaled(f32 s) {
        Affine a;
        a.m[0][0] = a.m[1][1] = a.m[2][2] = s;
        return a;
    }

    const VfEngine& m_e;
    const EntityRuntime& m_r;
    const ecs::ComponentEntry &m_transform, &m_previous, &m_model, &m_anim, &m_attach, &m_view_model;
    f32 m_part;
};

struct Drawn {
    VfEntity id;
    const EntityModel* model;
    f32 distance; // squared
    u32 first;    // of its parts in the scene
    bool held;
    bool hands; // at the eye
    Place at;
};

// A round shadow on the blocks below the feet; it fades with the height.
void add_shadow(const VfEngine& e, const Drawn& d, render::EntityScene* s) {
    constexpr i32 kDown = 4;
    const f32 size = std::sqrt(d.at.to.m[0][1] * d.at.to.m[0][1] + d.at.to.m[1][1] * d.at.to.m[1][1] +
                               d.at.to.m[2][1] * d.at.to.m[2][1]) /
                     entity::kMetresPerVoxel;
    const f64 r = static_cast<f64>(std::min(2.5f, d.model->footprint * size));
    const VfDVec3 p = d.at.pos;
    if (r <= 0) {
        return;
    }
    const auto low = [](f64 v) { return static_cast<i32>(std::floor(v)); };
    const auto cube = [&](IVec3 at) {
        u32 state = 0;
        return e.voxels.world.get(at, world::kBlocks, &state) &&
               (e.voxels.registry.flags(static_cast<world::VoxelState>(state)) & world::kVoxelFullCube) !=
                   0 &&
               (e.voxels.registry.flags(static_cast<world::VoxelState>(state)) & world::kVoxelSolid) != 0;
    };
    const i32 feet = low(p.y + 0.1);
    for (i32 z = low(p.z - r); z <= low(p.z + r); ++z) {
        for (i32 x = low(p.x - r); x <= low(p.x + r); ++x) {
            if (cube({x, feet, z})) {
                continue; // a wall beside the feet
            }
            for (i32 y = feet - 1; y >= feet - kDown; --y) {
                if (!cube({x, y, z})) {
                    continue;
                }
                const f64 height = std::max(0.0, p.y - static_cast<f64>(y + 1));
                render::EntityShadow q{};
                q.corner[0] = static_cast<f32>(x - s->origin.x);
                q.corner[1] = static_cast<f32>(y + 1 - s->origin.y) + 0.004f;
                q.corner[2] = static_cast<f32>(z - s->origin.z);
                q.strength = 0.5f * static_cast<f32>(std::max(0.0, 1.0 - height / kDown));
                q.uv[0] = static_cast<f32>((static_cast<f64>(x) - p.x) / r);
                q.uv[1] = static_cast<f32>((static_cast<f64>(z) - p.z) / r);
                q.size = static_cast<f32>(1 / r);
                s->shadows.push_back(q);
                break;
            }
        }
    }
}

} // namespace

constexpr f32 kOwnHead = 0.7f; // nearer to the eye it follows, the camera sees the model from within

struct Root {
    VfEntity id;
    bool hands;
};

// Who carries it in the end, and whether that are the hands of the first person.
Root root_of(const VfEngine& e, VfEntity id) {
    const ecs::ComponentEntry& attach = *e.world.component(e.entities.attach);
    for (int depth = 0; depth < 8; ++depth) {
        const auto* a = static_cast<const VfAttach*>(e.world.get(id, attach));
        if (!a || !e.world.alive(a->to)) {
            break;
        }
        id = a->to;
    }
    return {id, e.world.has(id, *e.world.component(e.entities.view_model))};
}

void show_entities(VfEngine& e, render::Scene* scene) {
    EntityRuntime& r = e.entities;
    if (r.transform == 0 || r.models.all().empty()) {
        return;
    }
    render::EntityScene& s = scene->entities;
    const render::Vec3 eye = scene->camera.eye(), forward = scene->camera.forward();
    s.origin = {static_cast<i32>(std::floor(eye.x)), static_cast<i32>(std::floor(eye.y)),
                static_cast<i32>(std::floor(eye.z))};
    const Poser poser(e);
    std::vector<Drawn> list;
    const auto shows_hands = [&](VfEntity id) {
        const auto* v = static_cast<const VfViewModel*>(e.world.get(id, *e.world.component(r.view_model)));
        return e.view.first_person && v && v->of == e.view.follow;
    };
    e.world.query_each(r.q_drawn, [&](const VfEntity* ids, u32 count, void* const* columns) {
        const auto* models = static_cast<const VfModelRef*>(columns[0]);
        const auto* at = static_cast<const VfTransform*>(columns[1]);
        const auto* attach = static_cast<const VfAttach*>(columns[4]);
        const auto* hands = static_cast<const VfViewModel*>(columns[5]);
        for (u32 i = 0; i < count; ++i) {
            const EntityModel* m = r.models.find(models[i].model);
            const bool held = attach && e.world.alive(attach[i].to);
            if (!m) {
                continue;
            }
            const Root root = held || hands ? root_of(e, ids[i]) : Root{ids[i], false};
            if (root.hands
                    ? !shows_hands(root.id)
                    : (!at && !held) || (root.id == e.view.follow && scene->camera.distance < kOwnHead)) {
                continue;
            }
            f32 distance = 0;
            if (!held && !root.hands) { // a held one goes with its holder, wherever that is
                const f32 x = static_cast<f32>(at[i].pos.x - static_cast<f64>(eye.x)),
                          y = static_cast<f32>(at[i].pos.y - static_cast<f64>(eye.y)),
                          z = static_cast<f32>(at[i].pos.z - static_cast<f64>(eye.z));
                distance = x * x + y * y + z * z;
                const f32 size = m->radius * std::abs(at[i].scale) + static_cast<f32>(kJump);
                const f32 ahead = x * forward.x + y * forward.y + z * forward.z;
                if (!(distance < kFarthest * kFarthest) || (!scene->camera.ortho && ahead < -size) ||
                    (scene->world.cut && at[i].pos.y >= static_cast<f64>(scene->world.cut_y))) {
                    continue;
                }
            }
            list.push_back({ids[i], m, distance, 0, held, root.hands, {}});
        }
    });
    if (list.empty()) {
        return;
    }
    if (list.size() > kMaxDrawn) {
        std::nth_element(list.begin(), list.begin() + kMaxDrawn, list.end(),
                         [](const Drawn& a, const Drawn& b) {
                             return a.distance != b.distance ? a.distance < b.distance : a.id < b.id;
                         });
        list.resize(kMaxDrawn);
    }
    const EntityView& v = view_of(r);
    s.sources = v.sources;
    s.palette = v.palette;
    s.palette_of = v.palette_of;
    s.revision = v.revision;
    u32 parts = 0;
    for (Drawn& d : list) {
        d.first = parts;
        parts += static_cast<u32>(d.model->model.parts.size());
    }
    s.parts.resize(parts);
    struct Work {
        const Poser* poser;
        std::vector<Drawn>* list;
        render::EntityScene* scene;
    } work{&poser, &list, &s};
    e.jobs.parallel_for(
        static_cast<u32>(list.size()), 16,
        [](u32 begin, u32 end, void* user) {
            const Work& w = *static_cast<Work*>(user);
            Scratch scratch;
            for (u32 i = begin; i < end; ++i) {
                Drawn& d = (*w.list)[i];
                d.at = w.poser->place(d.id, &scratch);
                f32 frame = 0;
                const model::Clip* clip = d.at.ok ? w.poser->pose(d.id, *d.model, &scratch, &frame) : nullptr;
                Affine to = d.at.to;
                const VfDVec3& p = d.at.pos;
                const IVec3 o = w.scene->origin;
                to.m[0][3] += static_cast<f32>(p.x - static_cast<f64>(o.x));
                to.m[1][3] += static_cast<f32>(p.y - static_cast<f64>(o.y));
                to.m[2][3] += static_cast<f32>(p.z - static_cast<f64>(o.z));
                const IVec3 cell{static_cast<i32>(std::floor(p.x)),
                                 static_cast<i32>(std::floor(d.hands ? p.y : p.y + 0.5)),
                                 static_cast<i32>(std::floor(p.z))};
                for (u32 k = 0; k < d.model->model.parts.size(); ++k) {
                    render::EntityPart& out = w.scene->parts[d.first + k];
                    out.source = ~0u; // not drawn
                    if (!d.at.ok || !model::part_visible(d.model->model.parts[k], clip, frame)) {
                        continue;
                    }
                    const u32 bone = d.model->part_bone[k];
                    out.source = d.model->first_part + k;
                    out.cell = cell;
                    out.to = bone != ~0u ? to * scratch.bones[bone] : to;
                }
            }
        },
        &work);
    std::erase_if(s.parts, [](const render::EntityPart& p) { return p.source == ~0u; });
    for (const Drawn& d : list) {
        if (d.at.ok && !d.held && !d.hands && d.distance < kShadowsTo * kShadowsTo) {
            add_shadow(e, d, &s);
        }
    }
}

} // namespace vf
