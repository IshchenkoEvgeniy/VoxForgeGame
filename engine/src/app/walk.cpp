#include "app/walk.h"

#include "app/engine.h"
#include "core/profiler.h"

#include <algorithm>
#include <cmath>

namespace vf {
namespace {

using Mover = WalkRuntime::Mover;

constexpr f32 kGroundPull = 40, kAirPull = 12; // metres per second squared: how fast it gets to its speed
constexpr usize kLookAhead = 3;                // steps that are checked against the blocks every tick
constexpr f64 kGoalMoved = 0.75;

struct Row {
    VfEntity id;
    VfWalk* walk;
    const VfTransform* at;
    VfVelocity* velocity;
    const VfBody* body;
    Mover* mover;
};

void drop_path(Mover& m) {
    m.path.clear();
    m.next = 0;
    m.nearest = false;
    m.stuck = 0;
}

f64 flat(const VfDVec3& a, const VfDVec3& b) {
    return std::hypot(a.x - b.x, a.z - b.z);
}

f64 apart(const VfDVec3& a, const VfDVec3& b) {
    return std::hypot(a.x - b.x, a.y - b.y, a.z - b.z);
}

// Towards the wanted speed; a push from outside fades instead of being wiped out.
void steer(const Row& r, f32 x, f32 z, f32 dt) {
    VfVec3& v = r.velocity->linear;
    const f32 dx = x - v.x, dz = z - v.z, d = std::hypot(dx, dz);
    const bool held = (r.body->flags & (VF_BODY_GROUND | VF_BODY_CLIMB)) != 0;
    const f32 most = (held ? kGroundPull : kAirPull) * dt;
    const f32 part = d > most ? most / d : 1.0f;
    v.x += dx * part;
    v.z += dz * part;
    if (r.walk->turn > 0) {
        f32 turn = 0;
        if (std::hypot(x, z) > 0.1f) {
            const f32 wanted = std::atan2(x, z) * 180.0f / 3.14159265f;
            turn = std::remainder(wanted - r.at->rot.y, 360.0f) / dt;
        }
        r.velocity->turn = std::clamp(turn, -r.walk->turn, r.walk->turn);
    }
}

void give_up_for_now(Mover& m, u64 tick, f32 dt) { // 1, 2, 4, 8 seconds
    const u32 seconds = 1u << std::min(m.failed, 3u);
    m.wait_until = tick + static_cast<u64>(static_cast<f32>(seconds) / dt);
    m.failed = std::min(m.failed + 1, 100u);
}

void go(const VfEngine& e, const Row& r) {
    Mover& m = *r.mover;
    VfWalk& w = *r.walk;
    const VfDVec3 at = r.at->pos;
    const bool sane = std::isfinite(w.goal.x) && std::isfinite(w.goal.y) && std::isfinite(w.goal.z) &&
                      std::isfinite(w.speed) && e.dt > 0;
    if (w.on == 0 || !sane) {
        if (w.state != VF_WALK_IDLE) {
            w.state = VF_WALK_IDLE;
            drop_path(m);
            m.wants = false;
            m.failed = 0;
            m.wait_until = 0;
            steer(r, 0, 0, 1);
        }
        return;
    }
    const f32 near = std::max(w.near, 0.1f);
    if (nav::reached(at, w.goal, w.state == VF_WALK_ARRIVED ? near + 0.5f : near)) {
        if (w.state != VF_WALK_ARRIVED) {
            w.state = VF_WALK_ARRIVED;
            drop_path(m);
            m.wants = false;
            m.failed = 0;
            m.wait_until = 0;
        }
        steer(r, 0, 0, e.dt);
        return;
    }
    if (w.state == VF_WALK_IDLE || w.state == VF_WALK_ARRIVED) {
        w.state = VF_WALK_SEARCHING;
        m.wants = true;
    }
    const f64 moved = apart(w.goal, m.planned);
    if (moved > std::max(kGoalMoved, 0.15 * apart(w.goal, at)) && !m.queued) {
        m.wants = true; // the old path is still good for the first steps
        m.failed = 0;
        m.wait_until = std::min(m.wait_until, e.tick + 5);
    }
    if (m.path.empty()) {
        m.wants = true;
        steer(r, 0, 0, e.dt);
        return;
    }

    // The next steps, as the world is now.
    const nav::Walker body = walker_of(*r.body, w);
    world::Cells cells(e.voxels.world, e.voxels.registry, e.voxels.blocks.collision());
    const usize last = std::min(m.path.size(), m.next + kLookAhead);
    for (usize i = std::max<usize>(m.next, 1); i < last; ++i) {
        if (!nav::still_open(cells, body, m.path[i - 1], m.path[i])) {
            drop_path(m);
            m.wants = true;
            w.state = VF_WALK_SEARCHING;
            steer(r, 0, 0, e.dt);
            return;
        }
    }

    const f64 close = std::max(0.2, static_cast<f64>(w.speed * e.dt));
    while (m.next < m.path.size()) {
        const nav::Point& p = m.path[m.next];
        const f64 dy = std::abs(p.pos().y - at.y);
        if (flat(p.pos(), at) > close || dy > (p.kind == nav::Kind::Climb ? 0.15 : 0.6)) {
            break;
        }
        ++m.next;
        m.stuck = 0;
        m.closest = 1e9f;
    }
    VfDVec3 to = w.goal; // in the last cell: the goal itself
    nav::Kind kind = nav::Kind::Walk;
    if (m.next < m.path.size()) {
        to = m.path[m.next].pos();
        kind = m.path[m.next].kind;
    } else if (m.nearest || flat(at, w.goal) > 1.5) {
        if (w.state != VF_WALK_NO_WAY) {
            w.state = VF_WALK_NO_WAY;
            give_up_for_now(m, e.tick, e.dt);
        }
        m.wants = true; // later: the world may have changed
        drop_path(m);
        steer(r, 0, 0, e.dt);
        return;
    }

    const f32 left = static_cast<f32>(std::hypot(to.x - at.x, to.y - at.y, to.z - at.z));
    if (left < m.closest - 0.02f) {
        m.closest = left;
        m.stuck = 0;
    } else if (static_cast<f32>(++m.stuck) * e.dt > 0.8f) { // somebody or something is in the way
        drop_path(m);
        w.state = VF_WALK_NO_WAY;
        give_up_for_now(m, e.tick, e.dt);
        m.wants = true;
        steer(r, 0, 0, e.dt);
        return;
    }
    const f32 x = static_cast<f32>(to.x - at.x), z = static_cast<f32>(to.z - at.z), d = std::hypot(x, z);
    f32 speed = std::max(0.0f, std::min(w.speed, d / e.dt));
    const f32 rise = static_cast<f32>(to.y - at.y);
    VfVec3& v = r.velocity->linear;
    if ((r.body->flags & VF_BODY_CLIMB) != 0 && kind == nav::Kind::Climb) {
        v.y = std::clamp(rise / e.dt, -r.body->climb, r.body->climb);
        speed = rise > 0.05f && d > 0.5f ? 0.0f : speed; // up first, then off the ladder
    } else if (kind == nav::Kind::Jump && (r.body->flags & VF_BODY_GROUND) != 0 && rise > r.body->step &&
               d < 1.5f) {
        v.y = std::sqrt(2 * std::max(r.body->gravity, 0.0f) * (rise + 0.15f));
    }
    steer(r, d > 1e-4f ? x / d * speed : 0.0f, d > 1e-4f ? z / d * speed : 0.0f, e.dt);
}

void take(const VfEngine& e, const Row& r, WalkRuntime::Running& run) {
    Mover& m = *r.mover;
    if (run.found == nav::Found::None || run.search.path().empty()) {
        drop_path(m);
        if (r.walk->on != 0 && run.found == nav::Found::None) {
            r.walk->state = VF_WALK_NO_WAY;
            give_up_for_now(m, e.tick, e.dt);
            m.wants = true;
            return;
        }
    }
    m.wants = false;
    m.path = run.search.path();
    m.nearest = run.found == nav::Found::Nearest;
    m.stuck = 0;
    m.closest = 1e9f;
    // It went on while the search ran: from the point next to it.
    m.next = 0;
    f64 best = 0.8;
    for (usize i = 0; i < std::min<usize>(m.path.size(), 12); ++i) {
        const f64 d = apart(m.path[i].pos(), r.at->pos);
        if (d < best) {
            best = d;
            m.next = i;
        }
    }
    if (!m.nearest) {
        m.failed = 0;
    }
    if (m.path.empty()) { // it stands in the cell of the goal already
        nav::Point here;
        here.cell = {static_cast<i32>(std::floor(r.walk->goal.x)),
                     static_cast<i32>(std::floor(r.at->pos.y + 1e-3)),
                     static_cast<i32>(std::floor(r.walk->goal.z))};
        m.path.push_back(here);
        m.next = 1;
    }
    if (r.walk->on != 0) {
        r.walk->state = VF_WALK_WALKING;
    }
}

} // namespace

nav::Walker walker_of(const VfBody& b, const VfWalk& w) {
    const auto within = [](f32 v, f32 lo, f32 hi) { return v >= lo ? std::min(v, hi) : lo; };
    return {within(b.width, 0.1f, 4), within(b.height, 0.1f, 8), within(b.step, 0, 1),
            within(w.jump, 0, 1.25f), within(w.drop, 0, 16),     b.climb > 0};
}

const char* walk_state_name(u32 state) {
    constexpr const char* kNames[] = {"idle", "searching", "walking", "arrived", "no_way"};
    return state < std::size(kNames) ? kNames[state] : "?";
}

VfResult walk_system(VfSystemCtx* ctx, const VfIter*, void*) {
    VfEngine& e = *ctx->engine;
    WalkRuntime& rt = e.walk;
    std::vector<Row> rows;
    e.world.query_each(e.entities.q_walkers, [&](const VfEntity* ids, u32 count, void* const* columns) {
        for (u32 i = 0; i < count; ++i) {
            rows.push_back({ids[i], static_cast<VfWalk*>(columns[0]) + i,
                            static_cast<const VfTransform*>(columns[1]) + i,
                            static_cast<VfVelocity*>(columns[2]) + i,
                            static_cast<const VfBody*>(columns[3]) + i, nullptr});
        }
    });
    if (rows.empty()) {
        rt.movers.clear();
        rt.queue.clear();
        rt.running.clear();
        return VF_OK;
    }
    VF_PROFILE_SCOPE("walk");
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.id < b.id; });
    for (const Row& r : rows) {
        rt.movers[r.id].seen = e.tick;
    }
    std::erase_if(rt.movers, [&](const auto& m) { return m.second.seen != e.tick; });
    for (Row& r : rows) {
        r.mover = &rt.movers.at(r.id);
    }
    struct Job {
        VfEngine* e;
        std::vector<Row>* rows;
        WalkRuntime* rt;
    } job{&e, &rows, &rt};
    // Each one writes only its own components and its own mover.
    e.jobs.parallel_for(
        static_cast<u32>(rows.size()), 16,
        [](u32 begin, u32 end, void* user) {
            const Job& j = *static_cast<Job*>(user);
            for (u32 i = begin; i < end; ++i) {
                go(*j.e, (*j.rows)[i]);
            }
        },
        &job);

    const auto row_of = [&](VfEntity id) -> Row* {
        const auto it =
            std::lower_bound(rows.begin(), rows.end(), id, [](const Row& r, VfEntity v) { return r.id < v; });
        return it != rows.end() && it->id == id ? &*it : nullptr;
    };
    for (Row& r : rows) {
        if (r.mover->wants && !r.mover->queued && e.tick >= r.mover->wait_until) {
            r.mover->queued = true;
            r.mover->wants = false;
            rt.queue.push_back(r.id);
        }
    }
    while (rt.running.size() < WalkRuntime::kSearches && !rt.queue.empty()) {
        Row* r = row_of(rt.queue.front());
        rt.queue.pop_front();
        if (!r) {
            continue;
        }
        if (r->walk->on == 0) {
            r->mover->queued = false;
            continue;
        }
        auto run = std::make_unique<WalkRuntime::Running>();
        run->who = r->id;
        r->mover->planned = r->walk->goal;
        run->search.start(walker_of(*r->body, *r->walk), r->at->pos, r->walk->goal, r->walk->near);
        rt.running.push_back(std::move(run));
        ++rt.searches;
    }
    e.jobs.parallel_for(
        static_cast<u32>(rt.running.size()), 1,
        [](u32 begin, u32 end, void* user) {
            const Job& j = *static_cast<Job*>(user);
            for (u32 i = begin; i < end; ++i) {
                WalkRuntime::Running& run = *j.rt->running[i];
                world::Cells cells(j.e->voxels.world, j.e->voxels.registry, j.e->voxels.blocks.collision());
                run.found = run.search.run(cells, WalkRuntime::kSlice);
            }
        },
        &job);
    std::erase_if(rt.running, [&](std::unique_ptr<WalkRuntime::Running>& run) {
        Row* r = row_of(run->who);
        if (r && run->found == nav::Found::Searching && r->walk->on != 0) {
            return false;
        }
        rt.looked_at += run->search.looked_at();
        if (r) {
            r->mover->queued = false;
            if (r->walk->on != 0) {
                take(e, *r, *run);
            }
        }
        return true;
    });
    return VF_OK;
}

} // namespace vf
