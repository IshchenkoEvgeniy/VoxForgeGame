#pragma once

#include "core/types.h"

#include <string>
#include <vector>

namespace vf {

struct LaunchArgs {
    std::string game_path;      // --game <path to game_*.dll>
    bool headless = false;      // --headless: no window, no GPU
    bool fast = false;          // --fast: headless ticks as fast as possible (no real-time pacing)
    u64 max_ticks = 0;          // --max-ticks N: exit after N ticks (0 = unlimited)
    double max_seconds = 0.0;   // --max-seconds S: exit after S wall-clock seconds
    std::string log_dir = "logs";
    u32 tick_rate = 30;         // --tick-rate N
#if defined(VF_DEV)
    bool hot_reload = true;     // --no-hot-reload
#else
    bool hot_reload = false;
#endif
    u64 force_reload_every = 0; // --force-reload-every N (dev/test): reload the game every N ticks
    bool help = false;
};

bool parse_args(const std::vector<std::string>& argv, LaunchArgs* out, std::string* error);
const char* usage();

} // namespace vf
