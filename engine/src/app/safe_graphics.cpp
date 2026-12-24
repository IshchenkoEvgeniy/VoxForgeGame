#include "app/safe_graphics.h"

#include "app/engine.h"
#include "core/json.h"
#include "core/log.h"
#include "platform/platform.h"

#include <format>
#include <toml++/toml.hpp>

namespace vf {
namespace {

constexpr u64 kClockSlack = 60; // the start of the computer is computed from two clocks

void write(const VfEngine& e) {
    const SafeGraphics& g = e.graphics;
    if (g.path.empty()) {
        return;
    }
    // Basic TOML strings escape like JSON.
    std::string text = "# Written by the engine: how the last window with this card ended.\ncard = ";
    json_append_escaped(text, e.renderer ? e.renderer->info().device_name : std::string());
    text += "\ndriver = ";
    json_append_escaped(text, g.record.driver);
    text += std::format("\nopen = {}\nlost = {}\nsafe = {}\nboot = {}\n", g.record.open, g.record.lost,
                        g.record.safe, g.record.boot);
    std::string error;
    if (!platform::file_write_atomic(g.path, text, &error)) {
        VF_WARN("render", "{}: {}", g.path, error);
    }
}

} // namespace

SafeReason safe_reason(const GraphicsRecord& last, std::string_view driver, u64 boot) {
    if (last.driver != driver) {
        return SafeReason::None; // a new driver gets a new chance
    }
    if (last.lost) {
        return SafeReason::Lost;
    }
    if (last.open && boot > last.boot + kClockSlack) {
        return SafeReason::Hung;
    }
    return last.safe ? SafeReason::Kept : SafeReason::None;
}

PictureSettings safe_picture(PictureSettings s) {
    s.shadows = 0;
    s.leaves = 0; // all without holes
    s.far = 0;
    return s;
}

void open_graphics(VfEngine& e) {
    SafeGraphics& g = e.graphics;
    const render::GpuInfo& info = e.renderer->info();
    g.path = std::format("{}graphics/{:04x}-{:04x}.toml", platform::user_config_dir(), info.vendor_id,
                         info.device_id);
    GraphicsRecord last;
    std::string text, error;
    if (platform::file_exists(g.path) && platform::file_read_all(g.path, &text, 65536, &error)) {
        if (const toml::parse_result t = toml::parse(text)) {
            last.driver = t["driver"].value_or(std::string());
            last.open = t["open"].value_or(false);
            last.lost = t["lost"].value_or(false);
            last.safe = t["safe"].value_or(false);
            last.boot = static_cast<u64>(t["boot"].value_or(i64{0}));
        }
    }
    const u64 boot = platform::boot_time();
    const SafeReason why = safe_reason(last, info.driver, boot);
    g.record = {info.driver, true, false, why != SafeReason::None, boot};
    if (why != SafeReason::None) {
        VF_WARN("render",
                "{}: no shadows, no holes in leaves, no far land. view.settings {{\"safe\": false}} "
                "brings them back",
                why == SafeReason::Lost   ? "the last window lost this graphics card"
                : why == SafeReason::Hung ? "the computer was restarted while a window was open"
                                          : "careful graphics are on for this card");
    }
    write(e);
}

void lose_graphics(VfEngine& e) {
    e.graphics.record.lost = true;
    e.graphics.record.open = false;
    write(e);
}

void close_graphics(VfEngine& e) {
    e.graphics.record.open = false;
    write(e);
}

void set_safe_graphics(VfEngine& e, bool safe) {
    if (e.graphics.record.safe != safe) {
        e.graphics.record.safe = safe;
        write(e);
    }
}

} // namespace vf
