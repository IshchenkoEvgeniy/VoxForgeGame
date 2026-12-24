// The time of day (engine/src/app/day).
#include "app/day.h"
#include "app/engine.h"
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
