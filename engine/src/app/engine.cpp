#include "app/engine.h"

#include "core/log.h"
#include "core/profiler.h"
#include "platform/platform.h"
#include "platform/window.h"

#include <cmath>
#include <cstdio>
#include <format>
#include <memory>

namespace vf {
namespace {

constexpr int kMaxTicksPerFrame = 8; // beyond this the game slows down instead of spiralling

constexpr VfPhaseId kPhases[] = {VF_PHASE_BEGIN_TICK, VF_PHASE_PRE_TICK,     VF_PHASE_TICK,
                                 VF_PHASE_POST_TICK,  VF_PHASE_WORLD_UPDATE, VF_PHASE_END_TICK};

void run_tick(VfEngine& e) {
    VF_PROFILE_SCOPE("tick");
    ++e.tick;
    log::set_tick(e.tick);
    for (VfPhaseId phase : kPhases) {
        e.systems.run_phase(e, phase, e.tick, e.dt);
    }

    // Tick boundary: the only place where the game module may be swapped.
    if (e.args.force_reload_every != 0 && e.tick % e.args.force_reload_every == 0 && e.game.loaded()) {
        std::string error;
        if (!e.game.reload(e, &error)) {
            VF_ERROR("game", "forced reload failed: {}", error);
        }
    } else if (e.args.hot_reload) {
        e.game.poll_hot_reload(e);
    }
}

int run_loop(VfEngine& e) {
    const u64 tick_ns = 1'000'000'000ull / e.args.tick_rate;
    const u64 start = platform::now_ns();
    u64 prev = start;
    u64 accumulator = 0;
    u64 title_time = start;
    u64 title_tick = 0;

    while (!e.quit) {
        if (platform::interrupt_requested()) {
            VF_INFO("engine", "interrupt requested");
            break;
        }
        if (e.window) {
            platform::WindowEvents events;
            platform::window_poll(e.window, &events);
            if (events.quit_requested) {
                VF_INFO("engine", "window closed");
                break;
            }
        }

        const u64 now = platform::now_ns();
        accumulator += now - prev;
        prev = now;

        for (int n = 0; e.args.fast || accumulator >= tick_ns; ++n) {
            if (n == kMaxTicksPerFrame) {
                if (!e.args.fast) {
                    accumulator = 0; // drop the backlog: simulation slows down (DF-style)
                }
                break;
            }
            if (!e.args.fast) {
                accumulator -= tick_ns;
            }
            run_tick(e);
            if (e.args.max_ticks != 0 && e.tick >= e.args.max_ticks) {
                VF_INFO("engine", "reached --max-ticks {}", e.args.max_ticks);
                e.quit = true;
                break;
            }
        }
        if (e.args.max_seconds > 0.0 &&
            static_cast<double>(platform::now_ns() - start) / 1e9 >= e.args.max_seconds) {
            VF_INFO("engine", "reached --max-seconds {}", e.args.max_seconds);
            e.quit = true;
        }

        if (e.window) {
            VF_PROFILE_SCOPE("present");
            const float pulse = 0.5f + 0.5f * std::sin(static_cast<float>(e.tick) * 0.05f);
            platform::window_present_placeholder(e.window, 0.08f, 0.10f + 0.04f * pulse, 0.14f + 0.06f * pulse);
            const u64 t = platform::now_ns();
            if (t - title_time >= 500'000'000ull) {
                const double tps = static_cast<double>(e.tick - title_tick) / (static_cast<double>(t - title_time) / 1e9);
                const std::string title = std::format("VoxForge — {} — tick {} — {:.1f} TPS",
                                                      e.game.loaded() ? e.game.name() : "no game", e.tick, tps);
                platform::window_set_title(e.window, title.c_str());
                title_time = t;
                title_tick = e.tick;
            }
        } else if (!e.args.fast && accumulator < tick_ns) {
            platform::sleep_ns(tick_ns - accumulator);
        }
        VF_PROFILE_FRAME();
    }
    return 0;
}

} // namespace

int engine_run() {
    platform::install_interrupt_handler();

    LaunchArgs args;
    std::string error;
    if (!parse_args(platform::command_line_args(), &args, &error)) {
        std::fprintf(stderr, "error: %s\n%s", error.c_str(), usage());
        return 2;
    }
    if (args.help) {
        std::fputs(usage(), stdout);
        return 0;
    }

    if (!log::init({args.log_dir, true, log::Level::Debug})) {
        std::fprintf(stderr, "warning: cannot open log file in '%s', logging to console only\n",
                     args.log_dir.c_str());
    }
    VF_PROFILE_THREAD_NAME("main");

    auto engine = std::make_unique<VfEngine>();
    VfEngine& e = *engine;
    e.args = args;
    e.dt = 1.0f / static_cast<float>(args.tick_rate);

#if defined(VF_DEV)
    constexpr const char* kBuild = "dev";
#else
    constexpr const char* kBuild = "release";
#endif
    VF_INFO("engine", "VoxForge engine starting: ABI {}.{}, {} build, {} TPS, {}", VF_ABI_MAJOR, VF_ABI_MINOR,
                kBuild, args.tick_rate, args.headless ? "headless" : "windowed");

    int exit_code = 0;
    if (!args.headless) {
        e.window = platform::window_create("VoxForge", 1280, 720, &error);
        if (!e.window) {
            VF_ERROR("engine", "cannot create window: {}", error);
            exit_code = 2;
        }
    }
    if (exit_code == 0) {
        if (args.game_path.empty()) {
            VF_WARN("engine", "no --game given: running the engine without a game");
        } else if (!e.game.load(e, args.game_path, &error)) {
            VF_ERROR("engine", "{}", error);
            exit_code = 2;
        }
    }
    if (exit_code == 0) {
        exit_code = run_loop(e);
    }

    e.game.unload(e);
    if (e.window) {
        platform::window_destroy(e.window);
        e.window = nullptr;
    }
    VF_INFO("engine", "shutdown complete after {} ticks (exit code {})", e.tick, exit_code);
    log::shutdown();
    return exit_code;
}

} // namespace vf
