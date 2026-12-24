#pragma once

#include "vf/vf_api.h"

#include "core/types.h"
#include "nav/path.h"

#include <deque>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

struct VfEngine;

// Entities with core:walk find their way and go it (docs/architecture/06, "Навигация"; ADR-078).
namespace vf {

struct WalkRuntime {
    static constexpr u32 kSearches = 16; // at once
    static constexpr u32 kSlice = 192;   // cells per search and tick

    struct Mover {
        std::vector<nav::Point> path;
        usize next = 0;       // the point it goes to
        VfDVec3 planned{};    // the goal that `path` leads to
        bool nearest = false; // the path ends where the goal is closest, not at it
        bool wants = false, queued = false;
        u64 wait_until = 0; // tick: no new search before
        u32 failed = 0;     // in a row
        f32 closest = 0;    // to the next point
        u32 stuck = 0;      // ticks without coming closer
        u64 seen = 0;
    };
    std::unordered_map<VfEntity, Mover> movers; // never iterated for results
    std::deque<VfEntity> queue;                 // who waits for a search, first come first served
    struct Running {
        VfEntity who = 0;
        nav::Search search;
        nav::Found found = nav::Found::Searching;
    };
    std::vector<std::unique_ptr<Running>> running;
    u64 searches = 0, looked_at = 0; // since the start
};

VfResult walk_system(VfSystemCtx* ctx, const VfIter* it, void*); // core:walk, before core:physics
nav::Walker walker_of(const VfBody& b, const VfWalk& w);
const char* walk_state_name(u32 state);

} // namespace vf
