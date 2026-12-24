#include "app/day.h"

#include "app/engine.h"
#include "core/assert.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <numbers>

namespace vf {
namespace {

constexpr f64 kTwilight = 0.9; // hours before and after sunrise and sunset

f64 rise(f64 from, f64 to, f64 at) {
    const f64 t = std::clamp((at - from) / (to - from), 0.0, 1.0);
    return t * t * (3 - 2 * t);
}

constexpr VfStr text(std::string_view s) {
    return VfStr{s.data(), s.size()};
}

} // namespace

VfDay default_day() {
    VfDay d{};
    d.hour = 12;
    d.day = 1;
    d.length = 1440;
    d.daylight = 1;
    return d;
}

f32 daylight_at(f64 hour) {
    return static_cast<f32>(rise(kSunrise - kTwilight, kSunrise + kTwilight, hour) *
                            (1 - rise(kSunset - kTwilight, kSunset + kTwilight, hour)));
}

SunPlace sun_at(f64 hour) {
    constexpr f64 kDay = kSunset - kSunrise, kTilt = 0.45; // radians: at noon it stands towards +Z
    const f64 since = hour - kSunrise;
    const f64 turn = since >= 0 && since <= kDay ? since / kDay
                                                 : 1 + (since < 0 ? since + 24 - kDay : since - kDay) /
                                                           (24 - kDay); // below the ground
    const f64 a = turn * std::numbers::pi;
    return {static_cast<f32>(std::cos(a)), static_cast<f32>(std::sin(a) * std::cos(kTilt)),
            static_cast<f32>(std::sin(a) * std::sin(kTilt))};
}

void register_day(VfEngine& e) {
    const auto field = [](std::string_view name, u32 type, usize offset, std::string_view doc) {
        VfFieldDesc f{};
        f.name = text(name);
        f.type = type;
        f.offset = static_cast<u32>(offset);
        f.array_len = 1;
        f.doc = text(doc);
        return f;
    };
    const VfFieldDesc fields[] = {
        field("hour", VF_FIELD_F64, offsetof(VfDay, hour), "0..24"),
        field("day", VF_FIELD_U32, offsetof(VfDay, day), "grows at midnight"),
        field("on", VF_FIELD_U32, offsetof(VfDay, on),
              "0: the clock stands and the light is that of no hour"),
        field("length", VF_FIELD_F32, offsetof(VfDay, length), "seconds in a day"),
        field("daylight", VF_FIELD_F32, offsetof(VfDay, daylight), "0 at night, 1 by day; 1 while off")};
    VfTypeDesc desc{};
    desc.struct_size = sizeof(VfTypeDesc);
    desc.name = text(VF_RESOURCE_DAY);
    desc.version = 1;
    desc.size = sizeof(VfDay);
    desc.align = alignof(VfDay);
    desc.fields = fields;
    desc.field_count = static_cast<u32>(std::size(fields));
    desc.doc = text("Time of day of the world (read-only for games, set it with world.time.set). Saved.");
    const VfDay initial = default_day();
    std::string error;
    VF_VERIFY(e.resources.add(desc, &initial, &e.day_resource, &error) == VF_OK,
              "core:day registration failed");
}

VfDay* day_of(VfEngine& e) {
    ResourceEntry* r = e.resources.get(e.day_resource);
    return r ? static_cast<VfDay*>(r->data) : nullptr;
}

void run_day(VfEngine& e) {
    VfDay* d = day_of(e);
    if (!d || d->on == 0) {
        return;
    }
    d->hour += 24.0 / (static_cast<f64>(d->length) * e.args.tick_rate);
    if (d->hour >= 24) {
        d->hour -= 24;
        ++d->day;
    }
    d->daylight = daylight_at(d->hour);
}

} // namespace vf
