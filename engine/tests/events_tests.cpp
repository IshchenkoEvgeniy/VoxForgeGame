// Tests of event channels (engine/src/app/events.*) through the VfEngineApi a game uses: delivery
// once per reader, two-tick lifetime, deterministic order with any thread count, provisional
// entity ids, capacity, commands and hot reload continuity.
#include "api/engine_api.h"
#include "app/engine.h"
#include "test.h"

#include <cstring>
#include <string>
#include <vector>

namespace {

using vf::u32;
using vf::u64;
using vf::u8;

constexpr VfStr lit(const char* s) {
    return VfStr{s, std::char_traits<char>::length(s)};
}

struct Counter {
    u32 value;
};
const VfFieldDesc kCounterFields[] = {{lit("value"), VF_FIELD_U32, 0, 1, 0, {}, {}, {}, nullptr, nullptr}};

struct Hit {
    VfEntity entity;
    u32 value;
    u32 pad;
};
const VfFieldDesc kHitFields[] = {
    {lit("entity"), VF_FIELD_ENTITY, 0, 1, 0, {}, {}, {}, nullptr, nullptr},
    {lit("value"), VF_FIELD_U32, 8, 1, 0, {}, {}, {}, nullptr, nullptr},
};

VfTypeDesc type(const char* name, u32 size, u32 align, const VfFieldDesc* fields, u32 count) {
    VfTypeDesc d{};
    d.struct_size = sizeof(VfTypeDesc);
    d.name = lit(name);
    d.version = 1;
    d.size = size;
    d.align = align;
    d.fields = fields;
    d.field_count = count;
    return d;
}

const VfEngineApi& api() {
    return *vf::api::engine_api();
}

struct Fixture {
    VfEngine e;
    VfComponentId counter = 0;
    VfEventId hit = 0;
    u32 grain = 64;
    // Reader results, written on the main thread or by one task at a time (readers run alone).
    std::vector<Hit> seen;
    std::vector<u64> seen_tick;
    u32 spawned_alive = 0;

    explicit Fixture(u32 threads = 1, u32 capacity = 0) {
        e.jobs.start(threads);
        e.command_buffer.reset(&e.world, 0, true);
        std::string error;
        const VfTypeDesc c = type("t:counter", sizeof(Counter), 4, kCounterFields, 1);
        e.world.register_component(c, &counter, &error);
        e.registration_open = true;
        const VfTypeDesc h = type("t:hit", sizeof(Hit), 8, kHitFields, 2);
        api().event_register(&e, &h, capacity, &hit);
        e.registration_open = false;
    }

    void spawn(u32 n) {
        for (u32 i = 0; i < n; ++i) {
            const Counter v{i};
            const vf::ecs::ComponentEntry* comps[] = {e.world.component(counter)};
            const void* data[] = {&v};
            VfEntity id = 0;
            e.world.create_with(1, comps, data, 1, &id);
        }
    }

    VfResult add(const char* name, VfPhaseId phase, std::vector<VfTermDesc> terms, VfSystemFn fn,
                 u32 flags = 0) {
        VfSystemDesc d{};
        d.struct_size = sizeof(VfSystemDesc);
        d.name = lit(name);
        d.phase = phase;
        d.terms = terms.data();
        d.term_count = static_cast<u32>(terms.size());
        d.every_n_ticks = 1;
        d.flags = flags;
        d.grain = grain;
        d.fn = fn;
        d.user = this;
        std::string error;
        return e.systems.add(d, vf::kOwnerGame, e.world, e.resources, nullptr, &error);
    }

    void tick() {
        ++e.tick;
        e.events.begin_tick(e.tick);
        e.systems.run_phase(e, VF_PHASE_TICK, e.tick, e.dt);
        e.systems.run_phase(e, VF_PHASE_POST_TICK, e.tick, e.dt);
    }
};

Fixture& fx(void* user) {
    return *static_cast<Fixture*>(user);
}

// Tick: every entity whose counter is divisible by 7 sends a hit, then the counter grows.
VfResult send_hits(VfSystemCtx* ctx, const VfIter* it, void* user) {
    auto* c = static_cast<Counter*>(it->columns[0]);
    Hit buf[256];
    u32 n = 0;
    for (u32 i = 0; i < it->count; ++i) {
        if (c[i].value % 7 == 0) {
            buf[n++] = Hit{it->entities[i], c[i].value, 0};
        }
        c[i].value += 1;
    }
    return api().events_send(ctx, fx(user).hit, buf, n);
}

// No query: records every event it reads.
VfResult read_hits(VfSystemCtx* ctx, const VfIter* it, void* user) {
    const void* data = nullptr;
    u32 n = 0;
    if (const VfResult r = api().events_read(ctx, fx(user).hit, &data, &n); r != VF_OK) {
        return r;
    }
    const auto* hits = static_cast<const Hit*>(data);
    for (u32 i = 0; i < n; ++i) {
        fx(user).seen.push_back(hits[i]);
        fx(user).seen_tick.push_back(it->tick);
    }
    return VF_OK;
}

// Spawns one entity per call and reports it with its provisional id.
VfResult spawn_and_report(VfSystemCtx* ctx, const VfIter*, void* user) {
    Fixture& f = fx(user);
    const VfComponentId comps[] = {f.counter};
    VfEntity id = 0;
    if (const VfResult r = api().entities_spawn(ctx, comps, 1, nullptr, 1, &id); r != VF_OK) {
        return r;
    }
    const Hit h{id, 42, 0};
    return api().events_send(ctx, f.hit, &h, 1);
}

// Each hit is read exactly once, readers in a later phase see it in the same tick, readers in the
// same phase see it in the next tick, and channels keep two ticks of events.
void delivery(vf::test::Runner& t) {
    t.begin("events: each reader sees each event once; two-tick lifetime");
    Fixture f;
    f.spawn(700); // counters 0..699: 100 hits in tick 1
    VF_CHECK(t, f.add("t:send", VF_PHASE_TICK, {{f.counter, VF_ACCESS_WRITE}}, send_hits) == VF_OK);
    VF_CHECK(t, f.add("t:read", VF_PHASE_POST_TICK, {}, read_hits) == VF_OK);
    f.tick();
    VF_CHECK(t, f.seen.size() == 100); // same tick, later phase
    VF_CHECK(t, !f.seen.empty() && f.seen_tick.front() == 1);
    for (int i = 0; i < 6; ++i) {
        f.tick();
    }
    VF_CHECK(t, f.seen.size() == 700); // 100 per tick, none twice
    const vf::EventChannel* c = f.e.events.get(f.hit);
    f.e.events.begin_tick(f.e.tick + 1); // the next tick starts: only tick 7 stays
    VF_CHECK(t, c->count == 100);
    VF_CHECK(t, c->sent_total == 700 && c->dropped_total == 0);

    t.begin("events: a reader in the same phase sees events in the next tick");
    Fixture g;
    g.spawn(70);
    VF_CHECK(t, g.add("t:send", VF_PHASE_TICK, {{g.counter, VF_ACCESS_WRITE}}, send_hits) == VF_OK);
    VF_CHECK(t, g.add("t:read", VF_PHASE_TICK, {}, read_hits) == VF_OK);
    g.tick();
    VF_CHECK(t, g.seen.empty());
    g.tick();
    VF_CHECK(t, g.seen.size() == 10 && g.seen_tick.front() == 2);
}

// Merge order follows tasks, not threads: the event stream is identical with 1, 4 and 8 threads.
void deterministic_order(vf::test::Runner& t) {
    t.begin("events: identical event order with 1, 4 and 8 threads");
    std::vector<VfEntity> reference;
    for (u32 threads : {1u, 4u, 8u}) {
        Fixture f(threads);
        f.spawn(5000);
        f.add("t:send", VF_PHASE_TICK, {{f.counter, VF_ACCESS_WRITE}}, send_hits);
        f.add("t:read", VF_PHASE_POST_TICK, {}, read_hits);
        for (int i = 0; i < 10; ++i) {
            f.tick();
        }
        std::vector<VfEntity> order;
        for (const Hit& h : f.seen) {
            order.push_back(h.entity);
        }
        if (threads == 1) {
            reference = order;
            VF_CHECK(t, order.size() > 5000);
        } else {
            VF_CHECK(t, order == reference);
        }
    }
}

void provisional_ids(vf::test::Runner& t) {
    t.begin("events: provisional entity ids become real ids at the merge");
    Fixture f;
    VF_CHECK(t, f.add("t:spawn", VF_PHASE_TICK, {}, spawn_and_report) == VF_OK);
    VF_CHECK(t, f.add("t:read", VF_PHASE_POST_TICK, {}, read_hits) == VF_OK);
    f.tick();
    VF_CHECK(t, f.seen.size() == 1);
    VF_CHECK(t, !f.seen.empty() && !vf::ecs::is_provisional(f.seen[0].entity));
    VF_CHECK(t, !f.seen.empty() && f.e.world.alive(f.seen[0].entity));
}

void capacity_and_commands(vf::test::Runner& t) {
    t.begin("events: capacity per tick drops the rest; commands send immediately");
    Fixture f(1, 50);
    f.spawn(700); // 100 hits per tick from 11 tasks (grain 64)
    f.add("t:send", VF_PHASE_TICK, {{f.counter, VF_ACCESS_WRITE}}, send_hits);
    f.add("t:read", VF_PHASE_POST_TICK, {}, read_hits);
    f.tick();
    const vf::EventChannel* c = f.e.events.get(f.hit);
    VF_CHECK(t, f.seen.size() == 50);
    VF_CHECK(t, c->dropped_total == 50);

    VfCmdCtx cmd;
    cmd.engine = &f.e;
    cmd.sys.engine = &f.e;
    cmd.sys.cmds = &f.e.command_buffer;
    // From a command: merged immediately, readable at once by commands, by systems in their next run.
    const Hit one{0, 99, 0};
    ++f.e.tick; // commands run at the start of the next tick (capacity of tick 1 is used up)
    f.e.events.begin_tick(f.e.tick);
    VF_CHECK(t, api().events_send(&cmd.sys, f.hit, &one, 1) == VF_OK);
    const void* data = nullptr;
    u32 n = 0;
    VF_CHECK(t, api().events_read(&cmd.sys, f.hit, &data, &n) == VF_OK);
    VF_CHECK(t, n == 51 && static_cast<const Hit*>(data)[n - 1].value == 99);
    f.seen.clear();
    f.e.systems.run_phase(f.e, VF_PHASE_POST_TICK, f.e.tick, f.e.dt); // reader only, no begin_tick
    VF_CHECK(t, f.seen.size() == 1 && f.seen[0].value == 99);
    VF_CHECK(t, api().events_send(&cmd.sys, 12345, &one, 1) == VF_ERR_INVALID_HANDLE);
}

void reload_continues(vf::test::Runner& t) {
    t.begin("events: a reloaded reader does not read events twice");
    Fixture f;
    f.spawn(70);
    f.add("t:send", VF_PHASE_TICK, {{f.counter, VF_ACCESS_WRITE}}, send_hits);
    f.add("t:read", VF_PHASE_POST_TICK, {}, read_hits);
    f.tick();
    VF_CHECK(t, f.seen.size() == 10);
    f.e.systems.remove_owner(vf::kOwnerGame, f.e.world); // hot reload: systems registered again
    f.add("t:send", VF_PHASE_TICK, {{f.counter, VF_ACCESS_WRITE}}, send_hits);
    f.add("t:read", VF_PHASE_POST_TICK, {}, read_hits);
    f.tick();
    VF_CHECK(t, f.seen.size() == 20); // tick 1 events are still retained but not read again
}

} // namespace

void run_events_tests(vf::test::Runner& t) {
    delivery(t);
    deterministic_order(t);
    provisional_ids(t);
    capacity_and_commands(t);
    reload_continues(t);
}
