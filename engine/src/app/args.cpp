#include "app/args.h"

#include <charconv>

namespace vf {
namespace {

template <typename T>
bool parse_number(const std::string& s, T* out) {
    const char* end = s.data() + s.size();
    auto [ptr, ec] = std::from_chars(s.data(), end, *out);
    return ec == std::errc() && ptr == end;
}

} // namespace

const char* usage() {
    return "usage: vfhost [options]\n"
           "  --game <path>             game module (game_*.dll)\n"
           "  --headless                run without a window\n"
           "  --fast                    tick as fast as possible (headless)\n"
           "  --max-ticks <n>           exit after n simulation ticks\n"
           "  --max-seconds <s>         exit after s seconds of wall-clock time\n"
           "  --tick-rate <n>           simulation ticks per second (default 30)\n"
           "  --log-dir <dir>           directory for latest.jsonl (default: logs)\n"
           "  --no-hot-reload           do not watch the game module for changes\n"
           "  --force-reload-every <n>  reload the game module every n ticks (testing)\n"
           "  --help                    show this help\n";
}

bool parse_args(const std::vector<std::string>& argv, LaunchArgs* out, std::string* error) {
    for (usize i = 0; i < argv.size(); ++i) {
        const std::string& a = argv[i];
        auto value = [&](const char* name) -> const std::string* {
            if (i + 1 >= argv.size()) {
                *error = std::string(name) + " requires a value";
                return nullptr;
            }
            return &argv[++i];
        };
        auto number = [&](const char* name, auto* dst) -> bool {
            const std::string* v = value(name);
            if (!v) {
                return false;
            }
            if (!parse_number(*v, dst)) {
                *error = std::string(name) + ": invalid number '" + *v + "'";
                return false;
            }
            return true;
        };

        if (a == "--help" || a == "-h") {
            out->help = true;
        } else if (a == "--game") {
            const std::string* v = value("--game");
            if (!v) {
                return false;
            }
            out->game_path = *v;
        } else if (a == "--headless") {
            out->headless = true;
        } else if (a == "--fast") {
            out->fast = true;
        } else if (a == "--max-ticks") {
            if (!number("--max-ticks", &out->max_ticks)) {
                return false;
            }
        } else if (a == "--max-seconds") {
            if (!number("--max-seconds", &out->max_seconds)) {
                return false;
            }
        } else if (a == "--tick-rate") {
            if (!number("--tick-rate", &out->tick_rate)) {
                return false;
            }
            if (out->tick_rate == 0 || out->tick_rate > 1000) {
                *error = "--tick-rate must be in 1..1000";
                return false;
            }
        } else if (a == "--log-dir") {
            const std::string* v = value("--log-dir");
            if (!v) {
                return false;
            }
            out->log_dir = *v;
        } else if (a == "--no-hot-reload") {
            out->hot_reload = false;
        } else if (a == "--force-reload-every") {
            if (!number("--force-reload-every", &out->force_reload_every)) {
                return false;
            }
        } else {
            *error = "unknown argument '" + a + "'";
            return false;
        }
    }
    if (out->fast && !out->headless) {
        *error = "--fast requires --headless";
        return false;
    }
    return true;
}

} // namespace vf
