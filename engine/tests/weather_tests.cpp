// The weather (engine/src/app/weather*, render/sky, ADR-094).
#include "app/engine.h"
#include "app/weather_view.h"
#include "render/sky.h"
#include "test.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>

namespace {

using namespace vf;
using vf::test::Runner;

struct World {
    std::unique_ptr<VfEngine> holder = std::make_unique<VfEngine>();
    VfEngine& e = *holder;
    bool ok = false;

    World() {
        e.args.tick_rate = 30;
        e.dt = 1.0f / 30;
        e.world_seed = 11;
        e.args.content = {"examples/content/nature"};
        e.jobs.start(1);
        e.command_buffer.reset(&e.world, 0, true);
        register_entity_types(e);
        register_weather(e);
        std::string error;
        ok = load_voxel_content(e, e.args.content) && load_sounds(e, &error) && load_weather(e, &error);
        if (!ok) {
            std::printf("    %s\n", error.c_str());
        }
        for (i32 i = 0; i < 18; ++i) {
            e.voxels.world.create_chunk({i % 3 - 1, i / 9, i / 3 % 3 - 1});
        }
        fill({{-32, 0, -32}, {63, 1, 63}}, "nature:stone");
    }
    void fill(IBox box, const std::string& name) {
        world::VoxelState s = 0;
        std::string error;
        ok = ok && e.voxels.registry.find_state(name, &s, &error);
        world::EditBuffer edits;
        edits.fill({box, world::kBlocks, u32{s}});
        const world::EditBuffer* list[] = {&edits};
        (void)apply_voxel_edits(e, list);
    }
    std::string at(IVec3 p) {
        u32 s = 0;
        return e.voxels.world.get(p, world::kBlocks, &s) ? e.voxels.registry.state_name(s) : "not loaded";
    }
    void run(u32 ticks) {
        for (u32 i = 0; i < ticks; ++i) {
            ++e.tick;
            ++e.ticks_run;
            e.events.begin_tick(e.tick);
            run_weather(e);
            begin_entity_tick(e);
            run_life(e);
        }
    }
    void set(const char* name, bool at_once = true) { set_weather(e, &e.weather.defs.at(name), at_once); }
    VfWeather& now() { return *weather_of(e); }
};

void changes(Runner& t) {
    t.begin("weather: none by itself, then it comes slowly, the rain after its clouds");
    World w;
    VF_CHECK(t, w.ok && w.e.weather.defs.size() == 5);
    const VfWeather none = w.now();
    w.run(100);
    VF_CHECK(t, std::memcmp(&none, &w.now(), sizeof(none)) == 0);
    w.set("nature:storm", false);
    bool smooth = true, after = true;
    for (u32 i = 0; i < 60 * 30; ++i) {
        const VfWeather was = w.now();
        w.run(1);
        const VfWeather& is = w.now();
        smooth = smooth && std::abs(is.rain - was.rain) < 0.01f && std::abs(is.clouds - was.clouds) < 0.01f &&
                 std::abs(is.wind_x - was.wind_x) < 0.01f;
        after = after && (is.rain == 0 || is.clouds >= 0.79f);
    }
    VF_CHECK(t, smooth && after);
    VF_CHECK(t, w.now().rain == 1 && w.now().clouds == 1 && w.now().wet == 1);
    VF_CHECK(t, std::abs(std::hypot(w.now().wind_x, w.now().wind_z) - 0.9f) < 0.01f);
    set_weather(w.e, nullptr, false);
    w.run(120 * 30);
    VF_CHECK(t, w.now().rain == 0 && w.now().wet == 0 && w.now().clouds == 0 && w.now().wind_x == 0);

    t.begin("weather: it changes by itself, the same way for the same seed");
    World a, b;
    a.now().on = b.now().on = 1;
    a.now().left = b.now().left = 0;
    u32 kinds = 0;
    VfStringId last = 0;
    bool same = true, other = true;
    for (u32 i = 0; i < 40; ++i) {
        a.now().left = b.now().left = 0;
        a.run(40);
        b.run(40);
        same = same && std::memcmp(&a.now(), &b.now(), sizeof(VfWeather)) == 0;
        other = other && a.now().now != last && a.now().left >= 100;
        kinds |= 1u << (a.now().now % 32);
        last = a.now().now;
    }
    VF_CHECK(t, same && other && (kinds & (kinds - 1)) != 0);
}

void falls(Runner& t) {
    t.begin("weather: rain falls under the open sky and puts out the fire there");
    World w;
    w.fill({{4, 6, 4}, {10, 6, 10}}, "nature:planks"); // a roof
    w.fill({{7, 2, 7}, {7, 2, 7}}, "nature:fire");
    w.fill({{-5, 2, -5}, {-5, 2, -5}}, "nature:fire");
    w.set("nature:rain");
    w.run(1);
    VF_CHECK(t, weather_at(w.e, {-5, 2, -5}).amount > 0.5f &&
                    weather_at(w.e, {-5, 2, -5}).falls == VF_FALLS_RAIN);
    VF_CHECK(t, weather_at(w.e, {7, 2, 7}).amount == 0);
    VF_CHECK(t, roof_of(w.e, 7, 7, 0, 40) == 7 && roof_of(w.e, -5, -5, 0, 40) == 2);
    VF_CHECK(t, roof_of(w.e, -5, -5, 10, 40) == 9);
    // Fire dies by itself sooner or later: what counts is how many are left outside and inside.
    const auto fires = [&](IVec3 from) {
        u32 n = 0;
        for (i32 i = 0; i < 36; ++i) {
            n += w.at(from + IVec3{i % 6, 0, i / 6}).starts_with("nature:fire") ? 1 : 0;
        }
        return n;
    };
    w.fill({{4, 2, 4}, {9, 2, 9}}, "nature:fire");
    w.fill({{-12, 2, -12}, {-7, 2, -7}}, "nature:fire");
    w.run(45);
    const u32 wet = fires({-12, 2, -12}), dry = fires({4, 2, 4});
    std::printf("    fires left: %u in the rain, %u under the roof\n", wet, dry);
    VF_CHECK(t, wet + 5 < dry);

    std::string error;
    t.begin("weather: lightning strikes the highest block near a source of interest");
    VF_CHECK(t, w.e.voxels.streamer.set_source({"here", {0, 4, 0}, 1, 1}, &error));
    w.set("nature:storm");
    u32 strikes = 0;
    bool on_top = true;
    for (u32 i = 0; i < 30 * 60 * 10; ++i) {
        ++w.e.tick;
        ++w.e.ticks_run;
        w.now().left = 100;
        w.e.events.begin_tick(w.e.tick);
        run_weather(w.e);
        if (w.e.weather.strike_run == w.e.ticks_run) {
            ++strikes;
            const f64* s = w.e.weather.strike;
            on_top = on_top && (s[1] == 2 || s[1] == 7) && std::abs(s[0]) < 97 && std::abs(s[2]) < 97;
        }
    }
    VF_CHECK(t, on_top);
    VF_CHECK(t, strikes > 5 && strikes < 70); // most of the square is not loaded
}

void carried(Runner& t) {
    t.begin("weather: a carried light does not go through walls");
    constexpr i32 kSide = render::kLightGrid, kMiddle = kSide / 2;
    std::vector<u8> opaque(usize{kSide} * kSide * kSide), reach(opaque.size());
    const auto at = [](i32 x, i32 y, i32 z) {
        return static_cast<usize>(kMiddle + x + kSide * (kMiddle + z + kSide * (kMiddle + y)));
    };
    spread_light(opaque.data(), 12, reach.data());
    VF_CHECK(t, reach[at(0, 0, 0)] == 255 && reach[at(10, 3, -5)] >= 254 && reach[at(14, 0, 0)] == 0);
    for (i32 y = -16; y < 16; ++y) {
        for (i32 z = -16; z < 16; ++z) {
            opaque[at(3, y, z)] = z == 0 && y == 0 ? 0 : 1; // a wall with a hole
        }
    }
    spread_light(opaque.data(), 12, reach.data());
    VF_CHECK(t, reach[at(3, 2, 2)] == 0 && reach[at(6, 5, 4)] <= 20 && reach[at(9, 0, 0)] == 255);
    VF_CHECK(t, reach[at(2, 5, 4)] >= 254);
    opaque[at(0, 0, 0)] = 1; // held into a wall
    spread_light(opaque.data(), 12, reach.data());
    VF_CHECK(t, reach[at(-5, 0, 0)] == 255);

    t.begin("weather: in a window the roofs around a walking eye stay right, also after a change");
    {
        World w;
        w.set("nature:rain");
        for (i32 i = 0; i < 12; ++i) {
            const IVec3 p{i * 7 % 60 - 25, 4 + i % 5, i * 11 % 60 - 25};
            w.fill({p, p + IVec3{3, 0, 2}}, "nature:planks");
        }
        int nothing = 0;
        w.e.window = reinterpret_cast<platform::Window*>(&nothing); // only asked whether there is one
        const auto wrong = [&] {
            render::AirScene s;
            show_weather(w.e, &s);
            u32 n = s.roofs.empty() ? 1u : 0u;
            for (i32 i = 0; i < static_cast<i32>(s.roofs.size()); ++i) {
                const i32 x = s.roofs_at.x + i % render::kRoofs, z = s.roofs_at.z + i / render::kRoofs;
                const i32 y = static_cast<i32>(std::floor(w.e.view.camera.eye().y));
                n += s.roofs[static_cast<usize>(i)] != roof_of(w.e, x, z, y - 40, y + 96) ? 1 : 0;
            }
            return n;
        };
        u32 bad = 0;
        w.e.view.camera.target = {0, 5, 0};
        w.e.view.camera.distance = 4;
        for (i32 i = 0; i < 40; ++i) {
            w.e.view.camera.target.x += 0.7f;
            w.e.view.camera.target.z -= 0.4f;
            bad += wrong();
        }
        VF_CHECK(t, bad == 0);
        w.fill({{0, 9, -10}, {12, 9, 0}}, "nature:planks");
        const u32 first = wrong();
        for (i32 i = 0; i < 22; ++i) {
            (void)wrong();
        }
        const u32 last = wrong();
        std::printf("    wrong columns: %u, then %u; eye %.1f %.1f %.1f\n", first, last,
                    static_cast<f64>(w.e.view.camera.eye().x), static_cast<f64>(w.e.view.camera.eye().y),
                    static_cast<f64>(w.e.view.camera.eye().z));
        VF_CHECK(t, first > 0 && last == 0);
        w.e.window = nullptr;
    }

    t.begin("weather: clouds hide the sun, no clouds change nothing");
    render::SkyLight s = render::day_sky({0, 1, 0});
    const render::SkyLight was = s;
    render::cover(&s, 0, 0);
    VF_CHECK(t, std::memcmp(&s, &was, sizeof(s)) == 0);
    render::cover(&s, 1, 0);
    VF_CHECK(t, s.direct.y < was.direct.y * 0.2f && s.sun < 0.01f && s.above.y > was.above.y * 0.5f);
    render::cover(&s, 0, 1);
    VF_CHECK(t, s.above.z > was.above.z);
}

} // namespace

void run_weather_tests(Runner& t) {
    changes(t);
    falls(t);
    carried(t);
}
