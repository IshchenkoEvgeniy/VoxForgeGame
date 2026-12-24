#include "app/args.h"

#include "platform/platform.h"

#include <charconv>

namespace vf {
namespace {

template <typename T> bool parse_number(const std::string& s, T* out) {
    const char* end = s.data() + s.size();
    auto [ptr, ec] = std::from_chars(s.data(), end, *out);
    return ec == std::errc() && ptr == end;
}

} // namespace

const char* usage() {
    return "usage: vfhost [options]\n"
           "  --game <path>             game module (game_*.dll)\n"
           "  --content <dir>           content pack folder with pack.toml (repeatable)\n"
           "  --world <terrain>         start in a new world of this terrain; it grows around the camera\n"
           "  --start <command>         run a command at the start: --start \"mygame.start {}\"\n"
           "  --replay <commands.jsonl> play the commands and the input of another run again; seed, tick "
           "rate,\n"
           "                            and unless given game and content are those of the journal\n"
           "  --crash-at <N>            test of the crash report: crash in the Nth tick\n"
           "  --headless                run without a window\n"
           "  --editor [file]           model editor: opens a model, .vox, stand, block model or .bbmodel\n"
           "  --launcher <file>         launcher window: starts what a *.vflaunch.toml file lists\n"
           "  --fast                    tick as fast as possible (headless)\n"
           "  --max-ticks <n>           exit after n simulation ticks\n"
           "  --max-seconds <s>         exit after s seconds of wall-clock time\n"
           "  --tick-rate <n>           simulation ticks per second (default 30)\n"
           "  --log-dir <dir>           directory for latest.jsonl (default: logs)\n"
           "  --no-hot-reload           do not watch the game module for changes\n"
           "  --watch-content           read content packs again when their files change (the window does)\n"
           "  --force-reload-every <n>  reload the game module every n ticks (testing)\n"
           "  --no-sound                do not open the sound card (audio.log works all the same)\n"
           "  --gpu <name>              use the graphics card with this in its name (see gpu.info)\n"
           "  --paused                  start paused (advance with the sim.step command)\n"
           "  --seed <n>|random         world seed (default 0x5EED000000000001)\n"
           "  --threads <n>             threads for systems and jobs incl. main (default: cores - 1)\n"
           "  --rpc <off|stdio|port>    JSON-RPC control server; port 0 = any free port\n"
           "                            (default: 0 in dev builds, off in release)\n"
           "  --rpc-file <path>         where the TCP port and token are written (default .vf/rpc.json)\n"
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
        } else if (a == "--content") {
            const std::string* v = value("--content");
            if (!v) {
                return false;
            }
            out->content.push_back(*v);
        } else if (a == "--world") {
            const std::string* v = value("--world");
            if (!v) {
                return false;
            }
            out->world = *v;
        } else if (a == "--no-sound") {
            out->no_sound = true;
        } else if (a == "--gpu") {
            const std::string* v = value("--gpu");
            if (!v) {
                return false;
            }
            out->gpu = *v;
        } else if (a == "--start") {
            const std::string* v = value("--start");
            if (!v) {
                return false;
            }
            out->start = *v;
        } else if (a == "--crash-at") {
            if (!number("--crash-at", &out->crash_at)) {
                return false;
            }
        } else if (a == "--replay") {
            const std::string* v = value("--replay");
            if (!v) {
                return false;
            }
            out->replay = *v;
        } else if (a == "--launcher") {
            const std::string* v = value("--launcher");
            if (!v) {
                return false;
            }
            out->launcher = *v;
        } else if (a == "--editor") {
            out->editor = true;
            if (i + 1 < argv.size() && argv[i + 1].rfind("--", 0) != 0) {
                out->editor_file = argv[++i];
            }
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
        } else if (a == "--watch-content") {
            out->watch_content = true;
        } else if (a == "--force-reload-every") {
            if (!number("--force-reload-every", &out->force_reload_every)) {
                return false;
            }
        } else if (a == "--threads") {
            if (!number("--threads", &out->threads)) {
                return false;
            }
            if (out->threads == 0 || out->threads > 64) {
                *error = "--threads must be in 1..64 (omit it for cores - 1)";
                return false;
            }
        } else if (a == "--paused") {
            out->paused = true;
        } else if (a == "--seed") {
            if (i + 1 < argv.size() && argv[i + 1] == "random") {
                ++i;
                out->seed = platform::random_seed();
            } else if (!number("--seed", &out->seed)) {
                return false;
            }
        } else if (a == "--rpc") {
            const std::string* v = value("--rpc");
            if (!v) {
                return false;
            }
            if (*v == "off") {
                out->rpc = LaunchArgs::RpcMode::Off;
            } else if (*v == "stdio") {
                out->rpc = LaunchArgs::RpcMode::Stdio;
            } else if (parse_number(*v, &out->rpc_port)) {
                out->rpc = LaunchArgs::RpcMode::Tcp;
            } else {
                *error = "--rpc expects off, stdio or a port number, got '" + *v + "'";
                return false;
            }
        } else if (a == "--rpc-file") {
            const std::string* v = value("--rpc-file");
            if (!v) {
                return false;
            }
            out->rpc_file = *v;
        } else {
            *error = "unknown argument '" + a + "'";
            return false;
        }
    }
    if (!out->launcher.empty() && (out->editor || !out->game_path.empty() || !out->world.empty())) {
        *error = "--launcher starts the others: it takes no --editor, --game or --world";
        return false;
    }
    if (!out->replay.empty() && (out->editor || !out->launcher.empty())) {
        *error = "--replay plays a world: it takes no --editor and no --launcher";
        return false;
    }
    if (out->fast && !out->headless) {
        *error = "--fast requires --headless";
        return false;
    }
    return true;
}

} // namespace vf
