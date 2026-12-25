#include "app/engine.h"
#include "app/entities.h"
#include "render/renderer.h"
#include "voxel/volume.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

// Entities of the world for the renderer: where they are between two ticks, their poses and shadows
// (docs/architecture/05-rendering.md, "Сущности").
namespace vf {

// What a core:variant makes of a model: the parts it shows and its colours. Entities that look alike share
// one.
struct EntityLook {
    std::vector<u32> parts; // indices, in the order of the model
    u32 palette = 0;
};
struct LookKey {
    const entity::EntityModel* model;
    VfVariant variant;
    bool operator==(const LookKey& o) const {
        return model == o.model && std::memcmp(&variant, &o.variant, sizeof(variant)) == 0;
    }
};
struct LookHash {
    usize operator()(const LookKey& k) const {
        u32 words[sizeof(VfVariant) / 4];
        std::memcpy(words, &k.variant, sizeof(words));
        u64 h = 0xcbf29ce484222325ull ^ k.model->id;
        for (const u32 w : words) {
            h = (h ^ w) * 0x100000001b3ull;
        }
        return static_cast<usize>(h ^ h >> 32);
    }
};

struct EntityView {
    u32 revision = 0, palette_revision = 0;
    std::vector<render::MeshSource> sources;
    std::vector<u32> palette;                                // of the models, then of the looks
    std::vector<u32> palette_of;                             // by source: the first colour of its model
    usize model_colors = 0;                                  // words of the palette before the looks
    std::unordered_map<LookKey, EntityLook, LookHash> looks; // stable addresses
};

namespace {

using entity::EntityModel;
using model::Affine;

constexpr f32 kFarthest = 192, kShadowsTo = 64; // metres
constexpr usize kMaxDrawn = 8192;               // the nearest ones
constexpr usize kMaxLooks = 8192;               // then those that are not seen are forgotten
constexpr f32 kHandScale = 0.3f;
constexpr f64 kJump = 4; // metres in a tick: not walked, appears there

EntityView& view_of(EntityRuntime& r) {
    if (!r.view) {
        r.view = std::make_shared<EntityView>();
    }
    EntityView& v = *r.view;
    if (v.revision == r.models.revision()) {
        return v;
    }
    const u32 palettes = v.palette_revision;
    v = EntityView{};
    v.revision = r.models.revision();
    v.palette_revision = palettes + 1;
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
    v.model_colors = v.palette.size();
    return v;
}

const EntityLook* look_of(EntityView& v, const EntityModel& m, const VfVariant& variant) {
    const auto [it, fresh] = v.looks.try_emplace(LookKey{&m, variant});
    EntityLook& look = it->second;
    if (!fresh) {
        return &look;
    }
    for (u32 i = 0; i < m.options.size(); ++i) {
        const VfStringId o = m.options[i];
        if (o == 0 ||
            std::find(std::begin(variant.show), std::end(variant.show), o) != std::end(variant.show)) {
            look.parts.push_back(i);
        }
    }
    look.palette = m.options.empty() ? 0 : v.palette_of[m.first_part];
    bool own = false;
    for (u32 i = 0; i < VF_VARIANT_TINTS; ++i) {
        const entity::ColorSlot* slot = m.slot(variant.slot[i]);
        if (!slot) {
            continue;
        }
        if (!own) { // a copy of the colours of the model
            own = true;
            const usize from = usize{look.palette} * 2, to = v.palette.size();
            v.palette.resize(to + m.model.palette.size() * 2);
            std::copy_n(v.palette.begin() + static_cast<std::ptrdiff_t>(from), m.model.palette.size() * 2,
                        v.palette.begin() + static_cast<std::ptrdiff_t>(to));
            look.palette = static_cast<u32>(to / 2);
        }
        const model::PaletteEntry& color = m.model.palette[slot->entries.front()];
        for (const u32 e : slot->entries) {
            const u32 rgb = entity::tinted(color, m.model.palette[e], variant.rgb[i]);
            u32& c = v.palette[(usize{look.palette} + e) * 2];
            c = (c & 0xFF000000u) | (rgb & 255) << 16 | (rgb & 0xFF00u) | rgb >> 16;
        }
    }
    return &look;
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
    model::Pose pose, from, under;
    std::vector<Affine> bones;
};

// Reads the world only: tasks of the frame call it side by side, no tick runs meanwhile.
class Poser {
  public:
    // `part`: of the way from the last tick but one to the last. `picture`: hands of the first person too,
    // they hang on the camera.
    Poser(const VfEngine& e, f32 part, bool picture)
        : m_e(e), m_r(e.entities), m_transform(*e.world.component(m_r.transform)),
          m_previous(*e.world.component(m_r.previous)), m_model(*e.world.component(m_r.model)),
          m_anim(*e.world.component(m_r.anim)), m_attach(*e.world.component(m_r.attach)),
          m_view_model(*e.world.component(m_r.view_model)), m_over(*e.world.component(m_r.anim_over)),
          m_part(part), m_picture(picture) {}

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
            // The matrix of the holder takes its voxels to metres; those of the item may have another size.
            const f32 metres = m ? m->metres : 1.0f / 16.0f, k = 1.0f / metres;
            const EntityModel* own = model_of(id);
            const Affine grip = shifted(a->offset.x * k, a->offset.y * k, a->offset.z * k) *
                                model::rotation_matrix({a->rot.x, a->rot.y, a->rot.z}) *
                                scaled(a->scale * (own ? own->metres / metres : 1.0f));
            out.pos = holder.pos;
            out.to = holder.to * hand * grip;
            out.ok = true;
            return out;
        }
        if (m_e.world.has(id, m_view_model)) {
            // Small and near instead of large and far: the same picture, but it does not reach into walls.
            // Not camera.eye(): far from the origin its f32 would move the hands away from the eye.
            const render::OrbitCamera& cam = m_e.view.camera;
            const render::Vec3 back = cam.forward() * cam.distance;
            const auto at = [](f32 target, f32 fine, f32 off) {
                return static_cast<f64>(target) + static_cast<f64>(fine) - static_cast<f64>(off);
            };
            out.pos = {at(cam.target.x, cam.fine.x, back.x), at(cam.target.y, cam.fine.y, back.y),
                       at(cam.target.z, cam.fine.z, back.z)};
            out.to = model::rotation_matrix({-m_e.view.eye_pitch, m_e.view.eye_yaw, 0}) *
                     scaled(kHandScale * metres_of(id));
            out.ok = m_picture && m_e.view.first_person;
            return out;
        }
        const auto* t = static_cast<const VfTransform*>(m_e.world.get(id, m_transform));
        if (!t) {
            return out;
        }
        const VfTransform now = between(*t, static_cast<const VfTransform*>(m_e.world.get(id, m_previous)));
        out.pos = now.pos;
        out.to =
            model::rotation_matrix({now.rot.x, now.rot.y, now.rot.z}) * scaled(now.scale * metres_of(id));
        out.ok = true;
        return out;
    }

    bool alive(VfEntity id) const { return m_e.world.alive(id); }

    const EntityModel* model_of(VfEntity id) const {
        const auto* m = static_cast<const VfModelRef*>(m_e.world.get(id, m_model));
        return m ? m_r.models.find(m->model) : nullptr;
    }

    f32 metres_of(VfEntity id) const {
        const EntityModel* m = model_of(id);
        return m ? m->metres : 1.0f / 16.0f;
    }

    // Matrices of the bones in s->bones. Returns the clip that decides which parts are shown.
    const model::Clip* pose(VfEntity id, const EntityModel& m, Scratch* s, f32* frame = nullptr) const {
        s->pose.bones.clear();
        const model::Clip* shown = nullptr;
        if (const auto* a = static_cast<const VfAnim*>(m_e.world.get(id, m_anim))) {
            shown = layer(*a, m, s, frame);
        }
        if (const auto* o = static_cast<const VfAnimOver*>(m_e.world.get(id, m_over))) {
            if (o->playing != 0 || o->blend < 1) {
                VfAnim a;
                std::memcpy(&a, o, sizeof(a));
                (void)layer(a, m, s, nullptr);
            }
            const auto turn = [&](f32 was, f32 is) { return was + (is - was) * m_part; };
            const model::Vec3 more{turn(o->turned_before.x, o->turned.x),
                                   turn(o->turned_before.y, o->turned.y),
                                   turn(o->turned_before.z, o->turned.z)};
            const u32 bone = more != model::Vec3{} ? m.bone(o->bone) : ~0u;
            if (bone != ~0u) {
                model::BonePose p = s->pose.get(m.model.rig.bones[bone].id);
                for (usize k = 0; k < 3; ++k) {
                    p.rotation[k] += more[k];
                }
                s->pose.set(p);
            }
        }
        model::bone_matrices(m.model.rig, s->pose, &s->bones);
        return shown;
    }

  private:
    // Puts the clips of `a` over s->pose. Returns the clip that is seen most, and its frame.
    const model::Clip* layer(const VfAnim& a, const EntityModel& m, Scratch* s, f32* frame) const {
        const f32 back = (1 - m_part) * m_e.dt;
        const entity::ClipInfo* now = m.clip(a.playing);
        const model::Clip* shown = nullptr;
        f32 at = 0;
        if (a.blend < 1) {
            s->under = s->pose;
        }
        if (now) {
            f32 time = a.time - (a.finished != 0 ? 0 : back * std::max(0.0f, a.speed));
            time = time >= 0 ? time : now->repeats && a.blend >= 1 ? time + now->period : 0.0f;
            at = model::clip_frame(*now->clip, static_cast<f64>(std::max(0.0f, time)));
            model::apply_clip(*now->clip, at, &s->pose);
            shown = now->clip;
        }
        if (a.blend < 1) {
            const f32 blend = std::max(0.0f, a.fade > 0 ? a.blend - back / a.fade : a.blend);
            const entity::ClipInfo* old = m.clip(a.from);
            s->from = s->under;
            f32 old_at = 0;
            if (old) {
                f32 time = a.from_time;
                if (old->repeats) { // between ticks too; one that plays once may have ended
                    time -= back * std::max(0.0f, a.speed);
                    time = time >= 0 ? time : time + old->period;
                }
                old_at = model::clip_frame(*old->clip, static_cast<f64>(std::max(0.0f, time)));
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
        return shown;
    }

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
    const ecs::ComponentEntry &m_transform, &m_previous, &m_model, &m_anim, &m_attach, &m_view_model, &m_over;
    f32 m_part;
    bool m_picture;
};

struct Drawn {
    VfEntity id;
    const EntityModel* model;
    const EntityLook* look; // nullptr: as in the file
    f32 distance;           // squared
    u32 first;              // of its parts in the scene
    bool held;
    bool hands; // at the eye
    Place at;
    u32 tint = 0; // render::EntityPart::tint
};

// A round shadow on the blocks below the feet; it fades with the height.
void add_shadow(const VfEngine& e, const Drawn& d, render::EntityScene* s) {
    constexpr i32 kDown = 4;
    const f32 size = std::sqrt(d.at.to.m[0][1] * d.at.to.m[0][1] + d.at.to.m[1][1] * d.at.to.m[1][1] +
                               d.at.to.m[2][1] * d.at.to.m[2][1]) /
                     d.model->metres;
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

struct PointFinder {
    Poser poser;
    Scratch scratch;
};

std::shared_ptr<PointFinder> point_finder(const VfEngine& e) {
    return std::make_shared<PointFinder>(PointFinder{Poser(e, 1.0f, false), {}});
}

bool find_point(PointFinder& f, const VfPointQuery& q, VfDVec3* out) {
    *out = {};
    const EntityModel* m = f.poser.alive(q.entity) ? f.poser.model_of(q.entity) : nullptr;
    if (!m) {
        return false;
    }
    const Place at = f.poser.place(q.entity, &f.scratch);
    if (!at.ok) {
        return false;
    }
    const f32 k = 1.0f / m->metres;
    model::Vec3 p{q.offset.x * k, q.offset.y * k, q.offset.z * k};
    if (q.bone != 0) {
        const u32 bone = m->bone(q.bone);
        if (bone == ~0u) {
            return false;
        }
        f.poser.pose(q.entity, *m, &f.scratch);
        const model::Vec3& end = m->model.rig.bones[bone].tail;
        p = f.scratch.bones[bone].point({p[0] + end[0], p[1] + end[1], p[2] + end[2]});
    }
    p = at.to.point(p);
    *out = {at.pos.x + static_cast<f64>(p[0]), at.pos.y + static_cast<f64>(p[1]),
            at.pos.z + static_cast<f64>(p[2])};
    return true;
}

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
    const Poser poser(e, e.view.tick_part, true);
    // Behind the camera, but the shadow may lie before it.
    const f32 behind = scene->world.clock && scene->world.shadows != 0 ? 16.0f : 0.0f;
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
                if (!(distance < kFarthest * kFarthest) || (!scene->camera.ortho && ahead < -size - behind) ||
                    (scene->world.cut && at[i].pos.y >= static_cast<f64>(scene->world.cut_y))) {
                    continue;
                }
            }
            list.push_back({ids[i], m, nullptr, distance, 0, held, root.hands, {}, 0});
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
    EntityView& v = view_of(r);
    if (v.looks.size() > kMaxLooks) {
        v.looks.clear();
        v.palette.resize(v.model_colors);
        ++v.palette_revision;
    }
    const ecs::ComponentEntry& variant = *e.world.component(r.variant);
    const ecs::ComponentEntry& tint = *e.world.component(r.tint);
    u32 parts = 0;
    for (Drawn& d : list) {
        if (const auto* wanted = static_cast<const VfVariant*>(e.world.get(d.id, variant))) {
            d.look = look_of(v, *d.model, *wanted);
        }
        if (const auto* over = static_cast<const VfTint*>(e.world.get(d.id, tint));
            over && over->amount > 0) {
            const f32 amount = std::min(over->amount, 1.0f) * 255.0f + 0.5f;
            d.tint = static_cast<u32>(amount) << 24 | (over->rgb & 0xFFFFFF);
        }
        d.first = parts;
        parts += static_cast<u32>(d.look ? d.look->parts.size() : d.model->model.parts.size());
    }
    s.sources = v.sources;
    s.revision = v.revision;
    s.palette = v.palette;
    s.palette_revision = v.palette_revision;
    s.parts.resize(parts);
    struct Work {
        const Poser* poser;
        std::vector<Drawn>* list;
        render::EntityScene* scene;
        const EntityView* view;
    } work{&poser, &list, &s, &v};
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
                const usize count = d.look ? d.look->parts.size() : d.model->model.parts.size();
                for (u32 n = 0; n < count; ++n) {
                    const u32 k = d.look ? d.look->parts[n] : n;
                    render::EntityPart& out = w.scene->parts[d.first + n];
                    out.source = ~0u; // not drawn
                    const bool chosen = d.look && d.model->options[k] != 0;
                    if (!d.at.ok || (!chosen && !model::part_visible(d.model->model.parts[k], clip, frame))) {
                        continue;
                    }
                    const u32 bone = d.model->part_bone[k];
                    out.source = d.model->first_part + k;
                    out.cell = cell;
                    out.palette = d.look ? d.look->palette : w.view->palette_of[out.source];
                    out.layer = n;
                    out.tint = d.tint;
                    out.casts = !d.hands;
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
