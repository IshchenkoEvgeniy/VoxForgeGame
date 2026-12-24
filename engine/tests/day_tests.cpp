// The time of day (engine/src/app/day).
#include "app/day.h"
#include "app/engine.h"
#include "render/sky.h"
#include "test.h"

#include <cmath>
#include <memory>

void run_day_tests(vf::test::Runner& t) {
    using namespace vf;
    t.begin("day: the sun rises in the east, stands high at noon and is gone at night");
    {
        const SunPlace rise = sun_at(kSunrise), noon = sun_at(12), set = sun_at(kSunset), night = sun_at(0);
        VF_CHECK(t, rise.x > 0.999f && std::abs(rise.y) < 1e-3f);
        VF_CHECK(t, noon.y > 0.85f && std::abs(noon.x) < 1e-3f);
        VF_CHECK(t, set.x < -0.999f && std::abs(set.y) < 1e-3f);
        VF_CHECK(t, night.y < -0.85f);
        bool smooth = true, unit = true;
        for (i32 i = 0; i < 2400; ++i) { // also over midnight
            const SunPlace a = sun_at(i / 100.0), b = sun_at((i + 1) % 2400 / 100.0);
            smooth = smooth && std::hypot(a.x - b.x, a.y - b.y, a.z - b.z) < 0.01f &&
                     std::abs(daylight_at(i / 100.0) - daylight_at((i + 1) % 2400 / 100.0)) < 0.02f;
            unit = unit && std::abs(std::hypot(a.x, a.y, a.z) - 1) < 1e-5f;
        }
        VF_CHECK(t, smooth);
        VF_CHECK(t, unit);
        VF_CHECK(t, daylight_at(12) == 1 && daylight_at(0) == 0 && daylight_at(23.99) == 0);
    }

    t.begin("day: the light goes over from the sun to the moon without a jump");
    {
        const auto at = [](i32 minute) {
            const SunPlace s = sun_at((minute % 1440) / 60.0);
            return render::sky_at({s.x, s.y, s.z});
        };
        // What a face that looks at the sky, and one that looks aside, gets of the light.
        const auto lit = [](const render::SkyLight& s, render::Vec3 n) {
            return s.direct.x * std::max(render::dot(n, s.to_light), 0.0f) + s.above.x;
        };
        f32 jump = 0;
        bool above = true;
        for (i32 m = 0; m < 1440; ++m) {
            const render::SkyLight a = at(m), b = at(m + 1);
            for (const render::Vec3 n :
                 {render::Vec3{0, 1, 0}, render::Vec3{1, 0, 0}, render::Vec3{-1, 0, 0}}) {
                jump = std::max(jump, std::abs(lit(a, n) - lit(b, n)));
            }
            jump = std::max({jump, std::abs(a.horizon.x - b.horizon.x), std::abs(a.dusk.x - b.dusk.x)});
            above = above && a.to_light.y > -0.01f;
        }
        VF_CHECK(t, jump < 0.03f);
        VF_CHECK(t, above);
        const render::SkyLight noon = at(720), old = render::day_sky(noon.to_sun), night = at(0);
        VF_CHECK(t, noon.direct.x == old.direct.x && noon.above.y == old.above.y && noon.stars == 0);
        VF_CHECK(t, night.stars == 1 && night.sun == 0 && night.above.y < 0.15f * noon.above.y);
    }

    t.begin("day: the clock stands until it is switched on, then a day has its length");
    {
        auto holder = std::make_unique<VfEngine>();
        VfEngine& e = *holder;
        e.args.tick_rate = 30;
        register_day(e);
        VfDay& d = *day_of(e);
        run_day(e);
        VF_CHECK(t, d.hour == 12 && d.daylight == 1);
        d.on = 1;
        d.length = 10;
        for (u32 i = 0; i < 10 * 30; ++i) {
            run_day(e);
        }
        VF_CHECK(t, d.day == 2 && std::abs(d.hour - 12) < 1e-6);
    }
}
