#pragma once

#include "core/types.h"

#include <string>
#include <vector>

namespace vf {

struct LaunchArgs {
    std::string game_path;            // --game <path to game_*.dll>
    std::vector<std::string> content; // --content <pack folder>, repeatable: voxel types
    std::string world;        // --world: a terrain of the packs, generated around the camera of the window
    std::string start;        // --start "<command> [json]": run once the world is there
    bool headless = false;    // --headless: no window, no GPU
    bool editor = false;      // --editor [file]: model editor mode (chapter 11)
    std::string replay;       // --replay <commands.jsonl>: plays the journal of another run
    std::string editor_file;  // the model to open (.vfmodel.toml or .vox); empty = a new model
    std::string launcher;     // --launcher <file.vflaunch.toml>: buttons that start programs of the project
    bool no_sound = false;    // --no-sound
    std::string gpu;          // --gpu <part of the name>: this graphics card, not the fastest one
    bool fast = false;        // --fast: headless ticks as fast as possible (no real-time pacing)
    u64 max_ticks = 0;        // --max-ticks N: exit after N ticks (0 = unlimited)
    double max_seconds = 0.0; // --max-seconds S: exit after S wall-clock seconds
    std::string log_dir = "logs";
    u32 tick_rate = 30; // --tick-rate N
#if defined(VF_DEV)
    bool hot_reload = true; // --no-hot-reload
#else
    bool hot_reload = false;
#endif
    bool watch_content = false;          // --watch-content: also without a window (it does by itself)
    u64 force_reload_every = 0;          // --force-reload-every N (dev/test): reload the game every N ticks
    bool paused = false;                 // --paused: start with the simulation paused (drive it via sim.step)
    u64 seed = 0x5EED'0000'0000'0001ull; // --seed N: world seed (all RNG streams derive from it)
    u32 threads = 0; // --threads N: threads for tick systems and jobs, incl. main (0 = cores - 1)

    // --rpc <mode>: control protocol. "off", "stdio", or a TCP port on 127.0.0.1 ("0" = any free port).
    enum class RpcMode { Off, Tcp, Stdio };
#if defined(VF_DEV)
    RpcMode rpc = RpcMode::Tcp;
#else
    RpcMode rpc = RpcMode::Off;
#endif
    u16 rpc_port = 0;
    std::string rpc_file = ".vf/rpc.json"; // --rpc-file: where port + token are written for clients
    u64 crash_at = 0;                      // --crash-at N (test): crashes in the Nth tick of the process
    bool help = false;
};

bool parse_args(const std::vector<std::string>& argv, LaunchArgs* out, std::string* error);
const char* usage();

} // namespace vf
