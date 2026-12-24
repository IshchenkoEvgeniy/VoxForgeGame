#pragma once

#include "vf/vf_api.h"

#include "core/types.h"
#include "model/model.h"

#include <deque>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace vf::jobs {
class Pool;
}
namespace vf::world {
struct ContentPack;
}

// Voxel models of entities (docs/architecture/03-ecs-and-simulation.md, "Сущности в мире"; ADR-056):
// <pack>/entities/<name>.vfmodel.toml is "pack:name". All are read when the engine starts: the
// simulation needs their clips (events, ends) also without a window.
namespace vf::entity {

struct ClipInfo {
    VfStringId name = 0;
    const model::Clip* clip = nullptr;
    bool repeats = false;
    f32 period = 0; // seconds until it repeats or ends (there and back for ping-pong)
    struct Event {
        f32 at = 0; // seconds; a ping-pong clip passes most of them twice
        VfStringId name = 0;
    };
    std::vector<Event> events; // by time
};

// A colour of the palette that core:variant can replace: "hair", and "hair.1", "hair.2" are its shades.
struct ColorSlot {
    VfStringId name = 0;
    std::vector<u32> entries; // palette indices, the colour itself first
};

struct EntityModel {
    std::string name; // "pack:name"
    VfStringId id = 0;
    std::string path;
    model::Model model; // evaluated
    std::vector<ClipInfo> clips;
    std::vector<VfStringId> bones;   // names, as rig.bones
    std::vector<u32> part_bone;      // by part: index into rig.bones, ~0u: none
    std::vector<VfStringId> options; // by part: core:variant must name it, 0: always shown
    std::vector<ColorSlot> slots;
    f32 metres = 1.0f / 16.0f;        // size of a voxel
    u32 first_part = 0;               // number of its first part among those of all models
    f32 radius = 0, footprint = 0.3f; // metres: around the origin; of the shadow

    const ClipInfo* clip(VfStringId clip) const;
    u32 bone(VfStringId name) const; // index, ~0u: none
    const ColorSlot* slot(VfStringId name) const;
};

// The colour `shade` of a slot when its colour becomes `rgb` (0xRRGGBB): as much lighter or darker as before.
u32 tinted(const model::PaletteEntry& color, const model::PaletteEntry& shade, u32 rgb);

class ModelLibrary {
  public:
    // Reads the models of all packs; appends every problem to `errors`.
    bool load(std::span<const world::ContentPack> packs, jobs::Pool* pool, std::vector<std::string>* errors);
    bool add(std::string name, model::Model m, jobs::Pool* pool, std::string* error);

    const EntityModel* find(VfStringId id) const {
        const auto it = m_by_id.find(id);
        return it == m_by_id.end() ? nullptr : it->second;
    }
    std::deque<EntityModel>& all() { return m_models; }
    const std::deque<EntityModel>& all() const { return m_models; }
    // Changes places with a library that was read later (or is put back): both get a new revision.
    void exchange(ModelLibrary& other) {
        const u32 revision = std::max(m_revision, other.m_revision) + 1;
        std::swap(*this, other);
        m_revision = other.m_revision = revision;
    }
    u32 part_count() const { return m_parts; }
    u32 revision() const { return m_revision; } // changes with the models

  private:
    std::deque<EntityModel> m_models; // stable addresses
    std::unordered_map<VfStringId, const EntityModel*> m_by_id;
    u32 m_parts = 0, m_revision = 1;
};

// One tick of an animation. Calls event(VfStringId name) for the clip events that were reached.
// `m` nullptr: an unknown model, only the choice of the clip is taken over.
template <class F> void advance(VfAnim& a, const EntityModel* m, f32 dt, F&& event) {
    bool start = false;
    const ClipInfo* back = m && a.restart == 0 && a.blend < 1 && a.clip == a.from && a.clip != a.playing
                               ? m->clip(a.clip)
                               : nullptr;
    if (back && back->repeats) { // changed its mind halfway: the same way back, no jump in the pose
        a.from = a.playing;
        a.playing = a.clip;
        const f32 time = a.time;
        a.time = a.from_time;
        a.from_time = time;
        a.finished = 0;
        a.blend = a.fade > 0 ? 1 - a.blend + dt / a.fade : 1.0f;
        a.blend = a.blend < 1 ? a.blend : 1.0f;
    } else if (a.clip != a.playing || a.restart != 0) {
        const bool first = a.playing == 0 && a.from == 0; // just spawned: nothing to fade from
        if (a.blend >= 0.5f) { // otherwise the older clip is still what one sees: keep fading from it
            a.from = a.playing;
            a.from_time = a.time;
        }
        a.playing = a.clip;
        a.time = 0;
        a.finished = 0;
        a.restart = 0;
        a.blend = a.fade > 0 && !first ? 0.0f : 1.0f;
        start = true;
    } else if (a.blend < 1) {
        a.blend = a.fade > 0 ? a.blend + dt / a.fade : 1.0f;
        a.blend = a.blend < 1 ? a.blend : 1.0f;
    }
    const f32 step = a.speed > 0 ? dt * (a.speed < 100 ? a.speed : 100.0f) : 0.0f;
    if (!m) {
        return;
    }
    if (const ClipInfo* f = a.blend < 1 ? m->clip(a.from) : nullptr) { // goes on while it fades
        a.from_time += step;
        for (int i = 0; f->repeats && a.from_time >= f->period && i < 8; ++i) {
            a.from_time -= f->period;
        }
        a.from_time = a.from_time < f->period ? a.from_time : f->period;
    }
    const ClipInfo* c = m->clip(a.playing);
    if (!c || a.finished != 0) {
        return;
    }
    // Events in (from, to]; from the start on also those at 0.
    const auto pass = [&](f32 from, f32 to, bool with_first) {
        for (const ClipInfo::Event& e : c->events) {
            if ((e.at > from || (with_first && e.at == from)) && e.at <= to) {
                event(e.name);
            }
        }
    };
    f32 from = a.time, to = a.time + step;
    for (int i = 0; c->repeats && to >= c->period && i < 8; ++i) { // bounded: very short, very fast clips
        pass(from, c->period, start);
        from = 0;
        start = true;
        to -= c->period;
    }
    to = to < c->period ? to : c->period;
    pass(from, to, start);
    a.time = to;
    a.finished = !c->repeats && to >= c->period ? 1 : 0;
}

} // namespace vf::entity
