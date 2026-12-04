// Tests of query systems and the scheduler (engine/src/app/systems.*), driven through the same
// VfEngineApi a game uses.
#include "api/engine_api.h"
#include "app/engine.h"
#include "test.h"

#include <atomic>
#include <cstddef>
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

VfTypeDesc type(const char* name, u32 size, const VfFieldDesc* fields, u32 count) {
    VfTypeDesc d{};
    d.struct_size = sizeof(VfTypeDesc);
    d.name = lit(name);
    d.version = 1;
    d.size = size;
    d.align = size == 0 ? 1 : 4;
    d.fields = fields;
    d.field_count = count;
    return d;
}

// Test fixture: an engine without a game, with a few components and an execution log.
struct Fixture {
    VfEngine e;
    VfComponentId counter = 0, bonus = 0, tag = 0, dead = 0;
    VfResourceId stats = 0;
    std::vector<std::string> log; // system names in call order
    u32 grain = 0;                // for systems added next
    std::atomic<u32> denied{0}, peeked{0};
    VfEntity first = 0;

    explicit Fixture(u32 threads = 1) {
        e.jobs.start(threads);
        e.command_buffer.reset(&e.world, 0, true);
        std::string error;
        const VfTypeDesc c = type("t:counter", sizeof(Counter), kCounterFields, 1);
        const VfTypeDesc b = type("t:bonus", sizeof(Counter), kCounterFields, 1);
        const VfTypeDesc t = type("t:tag", 0, nullptr, 0);
        const VfTypeDesc d = type("t:dead", 0, nullptr, 0);
        e.world.register_component(c, &counter, &error);
        e.world.register_component(b, &bonus, &error);
        e.world.register_component(t, &tag, &error);
        e.world.register_component(d, &dead, &error);
        const VfTypeDesc s = type("t:stats", sizeof(Counter), kCounterFields, 1);
        e.resources.add(s, nullptr, &stats, &error);
    }

    // Spawns n entities: counter = 0, with the tag, every third one also with bonus = 10.
    void spawn(u32 n) {
        for (u32 i = 0; i < n; ++i) {
            const Counter zero{0}, ten{10};
            std::vector<const vf::ecs::ComponentEntry*> comps = {e.world.component(counter),
                                                                 e.world.component(tag)};
            std::vector<const void*> data = {&zero, nullptr};
            if (i % 3 == 0) {
                comps.push_back(e.world.component(bonus));
                data.push_back(&ten);
            }
            VfEntity id = 0;
            e.world.create_with(1, comps.data(), data.data(), static_cast<u32>(comps.size()), &id);
        }
    }

    VfResult add(const char* name, std::vector<VfTermDesc> terms, VfSystemFn fn, u32 every = 1,
                 std::vector<VfResourceAccess> res = {}, std::vector<VfStr> after = {},
                 std::vector<VfStr> before = {}, std::string* error = nullptr) {
        VfSystemDesc d{};
        d.struct_size = sizeof(VfSystemDesc);
        d.name = lit(name);
        d.phase = VF_PHASE_TICK;
        d.terms = terms.data();
        d.term_count = static_cast<u32>(terms.size());
        d.resources = res.data();
        d.resource_count = static_cast<u32>(res.size());
        d.every_n_ticks = every;
        d.run_after = after.data();
        d.run_after_count = static_cast<u32>(after.size());
        d.run_before = before.data();
        d.run_before_count = static_cast<u32>(before.size());
        d.grain = grain;
        d.fn = fn;
        d.user = this;
        std::string local;
        return e.systems.add(d, vf::kOwnerGame, e.world, e.resources, nullptr, error ? error : &local);
    }

    void tick() {
        ++e.tick;
        e.systems.run_phase(e, VF_PHASE_TICK, e.tick, e.dt);
    }

    u64 sum(VfComponentId comp) const {
        u64 s = 0;
        const vf::ecs::ComponentEntry* c = e.world.component(comp);
        const vf::ecs::ComponentEntry* with[] = {c};
        e.world.each_table(with, 1, nullptr, 0, [&](const VfEntity*, u32 n, void* const* cols) {
            for (u32 i = 0; i < n; ++i) {
                s += static_cast<const Counter*>(cols[0])[i].value;
            }
        });
        return s;
    }
};

Fixture& fx(void* user) {
    return *static_cast<Fixture*>(user);
}

// counter += 1 (+ bonus where present, via an optional column).
VfResult add_one(VfSystemCtx*, const VfIter* it, void* user) {
    fx(user).log.emplace_back("add_one");
    auto* c = static_cast<Counter*>(it->columns[0]);
    const auto* b = static_cast<const Counter*>(it->columns[1]); // optional: NULL without bonus
    for (u32 i = 0; i < it->count; ++i) {
        c[i].value += 1 + (b ? b[i].value : 0);
    }
    return VF_OK;
}

VfResult named_a(VfSystemCtx*, const VfIter*, void* user) {
    fx(user).log.emplace_back("a");
    return VF_OK;
}
VfResult named_b(VfSystemCtx*, const VfIter*, void* user) {
    fx(user).log.emplace_back("b");
    return VF_OK;
}
VfResult named_c(VfSystemCtx*, const VfIter*, void* user) {
    fx(user).log.emplace_back("c");
    return VF_OK;
}

VfResult touch_stats(VfSystemCtx* ctx, const VfIter*, void* user) {
    void* p = nullptr;
    const VfResult r = vf::api::engine_api()->resource_get(ctx, fx(user).stats, &p);
    if (r == VF_OK) {
        static_cast<Counter*>(p)->value += 1;
    }
    fx(user).log.emplace_back(r == VF_OK ? "ok" : "denied");
    return VF_OK;
}

void query_columns(vf::test::Runner& t) {
    t.begin("systems: once per table, optional columns, filters");
    Fixture f;
    f.spawn(9); // 3 with bonus, 6 without: two tables
    VF_CHECK(
        t, f.add("t:add",
                 {{f.counter, VF_ACCESS_WRITE}, {f.bonus, VF_ACCESS_OPTIONAL_READ}, {f.tag, VF_ACCESS_WITH}},
                 add_one) == VF_OK);
    f.tick();
    VF_CHECK(t, f.log.size() == 2);              // two tables => two calls, not nine
    VF_CHECK(t, f.sum(f.counter) == 9 + 3 * 10); // bonus read only where present

    // WITHOUT: an entity with t:dead is skipped.
    Fixture g;
    g.spawn(3);
    const vf::ecs::ComponentEntry* dead = g.e.world.component(g.dead);
    const vf::ecs::ComponentEntry* with[] = {g.e.world.component(g.counter)};
    VfEntity first = 0;
    g.e.world.each_table(with, 1, nullptr, 0, [&](const VfEntity* ents, u32, void* const*) {
        if (first == 0) {
            first = ents[0];
        }
    });
    g.e.world.set(first, *dead, nullptr);
    VF_CHECK(
        t,
        g.add("t:add",
              {{g.counter, VF_ACCESS_WRITE}, {g.bonus, VF_ACCESS_OPTIONAL_READ}, {g.dead, VF_ACCESS_WITHOUT}},
              add_one) == VF_OK);
    g.tick();
    const auto* v = static_cast<const Counter*>(g.e.world.get(first, *g.e.world.component(g.counter)));
    VF_CHECK(t, v && v->value == 0);
}

void every_n(vf::test::Runner& t) {
    t.begin("systems: every = N visits each entity once per N ticks");
    Fixture f;
    f.spawn(25);
    VF_CHECK(t, f.add("t:add", {{f.counter, VF_ACCESS_WRITE}, {f.bonus, VF_ACCESS_OPTIONAL_READ}}, add_one,
                      10) == VF_OK);
    for (int i = 0; i < 10; ++i) {
        f.tick();
    }
    // 25 entities, 9 of them with bonus 10: one visit each in 10 ticks.
    VF_CHECK(t, f.sum(f.counter) == 25 + 9 * 10);
    for (int i = 0; i < 10; ++i) {
        f.tick();
    }
    VF_CHECK(t, f.sum(f.counter) == 2 * (25 + 9 * 10));
}

void ordering(vf::test::Runner& t) {
    t.begin("systems: run_after/run_before, otherwise registration order");
    Fixture f;
    // Registered c, b, a; declared: a before b, c after b => a, b, c.
    VF_CHECK(t, f.add("t:c", {}, named_c, 1, {}, {lit("t:b")}) == VF_OK);
    VF_CHECK(t, f.add("t:b", {}, named_b) == VF_OK);
    VF_CHECK(t, f.add("t:a", {}, named_a, 1, {}, {}, {lit("t:b")}) == VF_OK);
    f.tick();
    VF_CHECK(t, f.log == (std::vector<std::string>{"a", "b", "c"}));

    Fixture g; // no declarations: registration order
    g.add("t:c", {}, named_c);
    g.add("t:a", {}, named_a);
    g.tick();
    VF_CHECK(t, g.log == (std::vector<std::string>{"c", "a"}));
}

void resources_declared(vf::test::Runner& t) {
    t.begin("systems: resources must be declared");
    Fixture f;
    VF_CHECK(t, f.add("t:undeclared", {}, touch_stats) == VF_OK);
    VF_CHECK(t, f.add("t:declared", {}, touch_stats, 1, {{f.stats, VF_ACCESS_WRITE}}) == VF_OK);
    f.tick();
    VF_CHECK(t, f.log == (std::vector<std::string>{"denied", "ok"}));
    VF_CHECK(t, static_cast<const Counter*>(f.e.resources.get(f.stats)->data)->value == 1);
}

void rejected(vf::test::Runner& t) {
    t.begin("systems: invalid declarations are rejected with a reason");
    Fixture f;
    std::string error;
    VF_CHECK(t,
             f.add("t:x", {{f.tag, VF_ACCESS_READ}}, add_one, 1, {}, {}, {}, &error) == VF_ERR_INVALID_ARG &&
                 error.find("tag") != std::string::npos);
    VF_CHECK(t, f.add("t:y", {{f.counter, VF_ACCESS_WRITE}, {f.counter, VF_ACCESS_READ}}, add_one, 1, {}, {},
                      {}, &error) == VF_ERR_INVALID_ARG &&
                    error.find("twice") != std::string::npos);
    VF_CHECK(t,
             f.add("t:z", {{f.tag, VF_ACCESS_WITH}}, add_one, 1, {}, {}, {}, &error) == VF_ERR_INVALID_ARG);
    VF_CHECK(t,
             f.add("t:w", {}, add_one, 1, {{999, VF_ACCESS_READ}}, {}, {}, &error) == VF_ERR_INVALID_HANDLE);
}

void migration_keeps_queries(vf::test::Runner& t) {
    t.begin("systems: queries keep working after a component layout change");
    Fixture f;
    f.spawn(4);
    f.add("t:add", {{f.counter, VF_ACCESS_WRITE}, {f.bonus, VF_ACCESS_OPTIONAL_READ}}, add_one);
    f.tick();
    // Re-register t:counter with an extra field in front (hot reload with a changed struct).
    struct CounterV2 {
        u32 extra;
        u32 value;
    };
    const VfFieldDesc fields[] = {{lit("extra"), VF_FIELD_U32, 0, 1, 0, {}, {}, {}, nullptr, nullptr},
                                  {lit("value"), VF_FIELD_U32, 4, 1, 0, {}, {}, {}, nullptr, nullptr}};
    VfTypeDesc v2 = type("t:counter", sizeof(CounterV2), fields, 2);
    VfComponentId id = 0;
    std::string error;
    VF_CHECK(t, f.e.world.register_component(v2, &id, &error) == VF_OK && id == f.counter);
    // The system's cached query was rebuilt against the new flecs component.
    u64 values = 0, calls = 0;
    f.e.world.query_each(f.e.systems.all()[0].query, [&](const VfEntity*, u32 n, void* const* cols) {
        for (u32 i = 0; i < n; ++i) {
            values += static_cast<const CounterV2*>(cols[0])[i].value;
        }
        ++calls;
    });
    VF_CHECK(t, calls > 0 && values == 4 + 2 * 10); // migrated by name
}

// ---- parallel scheduling ----

// counter += 1 + rng % 7 + bonus (optional). Many tasks with a small grain.
VfResult grow(VfSystemCtx* ctx, const VfIter* it, void*) {
    const VfEngineApi* api = vf::api::engine_api();
    auto* c = static_cast<Counter*>(it->columns[0]);
    const auto* b = static_cast<const Counter*>(it->columns[1]);
    for (u32 i = 0; i < it->count; ++i) {
        c[i].value += 1 + static_cast<u32>(api->ctx_rng_u64(ctx, 0) % 7) + (b ? b[i].value : 0);
    }
    return VF_OK;
}

// Spawns a child next to some rows and destroys old rows: buffered, provisional ids per task.
VfResult spawner(VfSystemCtx* ctx, const VfIter* it, void* user) {
    const VfEngineApi* api = vf::api::engine_api();
    const auto* c = static_cast<const Counter*>(it->columns[0]);
    for (u32 i = 0; i < it->count; ++i) {
        if (c[i].value % 13 == 5) {
            const Counter v{c[i].value + 1};
            const VfComponentId comps[] = {fx(user).counter};
            const void* data[] = {&v};
            VfEntity out = 0;
            api->entities_spawn(ctx, comps, 1, data, 1, &out);
        } else if (c[i].value > 300) {
            api->entities_destroy(ctx, &it->entities[i], 1);
        }
    }
    return VF_OK;
}

VfResult decay(VfSystemCtx*, const VfIter* it, void*) {
    auto* b = static_cast<Counter*>(it->columns[0]);
    for (u32 i = 0; i < it->count; ++i) {
        b[i].value = b[i].value > 0 ? b[i].value - 1 : 0;
    }
    return VF_OK;
}

VfResult stats_tick(VfSystemCtx* ctx, const VfIter* it, void* user) {
    void* p = nullptr;
    if (vf::api::engine_api()->resource_get(ctx, fx(user).stats, &p) == VF_OK) {
        static_cast<Counter*>(p)->value += static_cast<u32>(it->tick);
    }
    return VF_OK;
}

// Reads a component of another entity: allowed with a lookup term, refused without one.
VfResult peek(VfSystemCtx* ctx, const VfIter*, void* user) {
    Fixture& f = fx(user);
    Counter v{};
    u8 present = 0;
    const VfResult r = vf::api::engine_api()->components_get(ctx, f.counter, &f.first, &v, &present, 1);
    (r == VF_OK ? f.peeked : f.denied).fetch_add(1);
    return VF_OK;
}

void build_world(Fixture& f) {
    f.spawn(3000);
    const vf::ecs::ComponentEntry* with[] = {f.e.world.component(f.counter)};
    f.e.world.each_table(with, 1, nullptr, 0, [&](const VfEntity* ents, u32, void* const*) {
        if (f.first == 0) {
            f.first = ents[0];
        }
    });
    f.grain = 64;
    f.add("t:grow", {{f.counter, VF_ACCESS_WRITE}, {f.bonus, VF_ACCESS_OPTIONAL_READ}}, grow);
    f.add("t:stats", {}, stats_tick, 1, {{f.stats, VF_ACCESS_WRITE}});
    f.add("t:spawner", {{f.counter, VF_ACCESS_READ}}, spawner);
    f.add("t:decay", {{f.bonus, VF_ACCESS_WRITE}}, decay);
    f.add("t:peek", {{f.counter, VF_ACCESS_LOOKUP}}, peek);
    f.add("t:sneaky", {}, peek); // no declaration: components_get must fail
}

const vf::SystemEntry* find_system(const Fixture& f, const char* name) {
    for (const vf::SystemEntry& s : f.e.systems.all()) {
        if (s.name == name) {
            return &s;
        }
    }
    return nullptr;
}

void waves(vf::test::Runner& t) {
    t.begin("systems: conflicting systems get later waves, the rest share one");
    Fixture f;
    build_world(f);
    f.e.systems.schedule(VF_PHASE_TICK);
    VF_CHECK(t, find_system(f, "t:grow")->wave == 0);
    VF_CHECK(t, find_system(f, "t:stats")->wave == 0);   // resource only: no conflict with grow
    VF_CHECK(t, find_system(f, "t:spawner")->wave == 1); // reads what grow writes
    VF_CHECK(t, find_system(f, "t:decay")->wave == 1);   // writes what grow reads
    VF_CHECK(t, find_system(f, "t:peek")->wave == 1);    // lookup of what grow writes
    VF_CHECK(t, find_system(f, "t:sneaky")->wave == 0);
    f.tick();
    VF_CHECK(t, f.peeked.load() == 1 && f.denied.load() == 1);
}

void threads_do_not_change_results(vf::test::Runner& t) {
    t.begin("systems: 1, 4 and 8 threads give the same world hash (rng, spawn, destroy, waves)");
    u64 hashes[3] = {};
    u64 counts[3] = {};
    const u32 threads[3] = {1, 4, 8};
    for (int k = 0; k < 3; ++k) {
        Fixture f(threads[k]);
        build_world(f);
        for (int i = 0; i < 20; ++i) {
            f.tick();
        }
        hashes[k] = f.e.world.hash();
        counts[k] = f.e.world.entity_count();
    }
    VF_CHECK(t, counts[0] > 3000); // the spawner really spawned
    VF_CHECK(t, hashes[0] == hashes[1] && hashes[0] == hashes[2]);
    VF_CHECK(t, counts[0] == counts[1] && counts[0] == counts[2]);
}
} // namespace

void run_systems_tests(vf::test::Runner& t) {
    query_columns(t);
    every_n(t);
    ordering(t);
    resources_declared(t);
    rejected(t);
    migration_keeps_queries(t);
    waves(t);
    threads_do_not_change_results(t);
}
