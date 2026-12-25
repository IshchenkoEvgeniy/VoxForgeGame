#pragma once

#include "vf/vf_api.h"

#include "core/json.h"
#include "core/types.h"
#include "nav/path.h"

#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

struct VfEngine;

// Creatures of the content packs, <pack>/creatures/*.toml: what they notice, what they do about it, where
// they appear (docs/architecture/06-world-systems.md, "Существа"; ADR-089). All they remember is in
// core:mind, so saves, hashes and replays hold them.
namespace vf {

struct CreatureRule { // the first one that fits is what the creature does
    enum class Act : u8 { Flee, Chase, Search, Wander, Rest };
    Act act = Act::Rest;
    VfStringId name = 0; // VfMind::doing
    std::vector<VfStringId> who;
    f32 within = 1000;               // metres
    f32 until = 0;                   // flee: goes on up to here
    f32 speed = 0;                   // metres per second
    f32 keep_lo = 0, keep_hi = 1.5f; // chase: stays at this distance
    f32 lose = 3;                    // seconds without noticing it
    f32 radius = 8;                  // wander: around its home
    f32 pause_lo = 2, pause_hi = 6;  // wander: seconds between two ways
    bool scared = false;             // only while it is
    bool surround = false;           // chase: from all sides
    i32 light = -1, dark = -1;       // at least, at most, 0..15, as bright as it is now
    f32 hour_from = -1, hour_to = -1;
    VfStringId clip = 0;
};

struct CreatureSpawn {
    bool on = false;
    f32 every = 10;          // seconds, on average less: a place must be found
    u32 most = 8;            // of its kind in the world
    f32 near = 24, far = 48; // metres from somebody with core:awake
    u32 group_lo = 1, group_hi = 1;
    i32 light = -1, dark = -1;
    f32 hour_from = -1, hour_to = -1;
    std::vector<std::string> ground; // types and tags; empty: any
};

struct CreatureKind { // [name]
    std::string name; // "pack:name"
    VfStringId id = 0, side = 0, model = 0;
    VfBody body{0.6f, 1.8f, 0.6f, 24, 3, 0, 0};
    f32 jump = 1.1f, drop = 3, turn = 540;
    f32 sight = 0, angle = 160, in_dark = 1; // metres; degrees altogether; part of the sight in full dark
    f32 hearing = 0;                         // times the metres a noise reaches
    f32 calls = 0;                           // metres: its own kind learns what it noticed
    f32 despawn = 0;                         // metres from everybody with core:awake; 0: stays
    bool persistent = false;
    VfStringId idle = 0, walk = 0, run = 0; // clips
    std::vector<CreatureRule> rules;
    CreatureSpawn spawn;
    std::string with; // JSON: more components
};

struct CreatureRuntime {
    static constexpr u32 kThink = 6; // ticks from one thought to the next
    std::map<std::string, CreatureKind, std::less<>> kinds;
    std::map<VfStringId, const CreatureKind*> by_id;
    VfComponentId mind = 0, side = 0;
    VfEventId noise = 0, scare = 0, spawned = 0;
    u32 q_minds = 0, q_sides = 0, q_awake = 0;
    u64 seen_until = 0; // generation of events
    u64 thoughts = 0, spawned_total = 0, gone_total = 0;
};

void register_creature_types(VfEngine& e);                          // with the entity types
[[nodiscard]] bool load_creatures(VfEngine& e, std::string* error); // of all packs; all or nothing
VfResult mind_system(VfSystemCtx* ctx, const VfIter* it, void*);    // core:mind, before core:walk
void run_spawns(VfEngine& e);                                       // start of a tick, after the entities
// A creature with everything its kind says. 0 and an error: `with` does not fit the game.
VfEntity spawn_creature(VfEngine& e, const CreatureKind& kind, const VfDVec3& at, f32 yaw, std::string* error,
                        bool natural = false);

} // namespace vf
