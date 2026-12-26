#pragma once

#include "vf/vf_api.h"

#include "core/types.h"
#include "entity/models.h"
#include "entity/sleep.h"
#include "entity/spatial.h"

#include <memory>
#include <utility>
#include <vector>

struct VfEngine;

namespace vf::render {
struct Scene;
}

namespace vf {

// Entities in the world (docs/architecture/03-ecs-and-simulation.md, "Сущности в мире"; ADR-056): the
// engine's own components and what the engine does with them at the start of a tick. Moving and
// animating are ordinary systems (core:move, core:animate).
struct EntityView; // app/entity_view.cpp: meshes and colours of the models for the renderer

struct EntityRuntime {
    // Component ids; 0 until register_entity_types.
    VfComponentId transform = 0, previous = 0, velocity = 0, model = 0, anim = 0, attach = 0, persistent = 0,
                  awake = 0, body = 0, look = 0, view_model = 0, variant = 0, mark = 0, tint = 0, shake = 0,
                  anim_over = 0;
    VfEventId clip_event = 0;
    VfComponentId emitter = 0; // sounds (app/sounds.h)
    VfEventId sound = 0;
    u32 q_emitters = 0;
    VfComponentId light = 0; // app/weather_view.h
    VfEventId lightning = 0; // app/weather.h
    u32 q_lights = 0;
    VfComponentId particles = 0; // app/particles.h
    VfEventId burst = 0;
    u32 q_particles = 0;
    VfComponentId walk = 0; // app/walk.h
    u32 q_walkers = 0;
    u32 q_transform = 0, q_moved = 0, q_new = 0, q_numbers = 0, q_attached = 0, q_drawn = 0;

    entity::ModelLibrary models;
    entity::SpatialIndex index;
    entity::SleepStore sleep;
    std::vector<std::pair<u64, VfEntity>> numbers; // of live entities, by number
    u64 numbers_seen = 0;                          // what they were made from
    u64 next_number = 1;
    u64 slept_total = 0, woken_total = 0, gone_total = 0;

    std::shared_ptr<EntityView> view; // made when they are drawn first

    // Reused between ticks.
    std::vector<u64> arrivals;
    std::vector<VfEntity> list;
    std::vector<entity::SleepStore::Woken> woken;
};

// core:* components and events, the systems core:move and core:animate. Before the game is loaded.
void register_entity_types(VfEngine& e);

// Start of a tick, after the chunks came and went: numbers for new entities, sleepers of loaded chunks
// wake, the previous positions are kept for the picture, the search index is built, entities of chunks
// that are gone fall asleep (core:persistent) or go.
void begin_entity_tick(VfEngine& e);

// Brings the search index and the numbers up to date (commands, between ticks).
void index_entities(VfEngine& e);
// Entities of the world for the picture at `e.view.tick_part` between the last two ticks.
void show_entities(VfEngine& e, render::Scene* scene);

// Where a point of the model of an entity is after the last tick (entities_points). False: no such one.
struct PointFinder;
std::shared_ptr<PointFinder> point_finder(const VfEngine& e);
bool find_point(PointFinder& f, const VfPointQuery& q, VfDVec3* out);

VfEntity entity_by_number(const VfEngine& e, u64 number); // 0: unknown or asleep
void number_entities(VfEngine& e);                        // gives new core:persistent entities their numbers
entity::References entity_references(VfEngine& e);

} // namespace vf
