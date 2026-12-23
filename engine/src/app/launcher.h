#pragma once

#include "launcher/launcher.h"
#include "platform/process.h"

#include <string>
#include <vector>

struct VfEngine;

namespace vf {

// The file given with --launcher and what was started from it (launcher.* commands, the launcher
// window). docs/architecture/11-voxel-editor.md, "Лаунчер"; ADR-060.
struct LauncherRuntime {
    enum class State : u8 { Idle, Running, Done, Failed, Stopped };
    struct Run {
        State state = State::Idle;
        platform::Process* process = nullptr;
        i32 exit_code = 0;
        u64 started_ns = 0, ended_ns = 0, asked_ns = 0; // asked: to close
        std::string log_path;
    };

    bool open = false;
    std::string path, folder;
    launcher::Board board;
    std::vector<Run> runs; // as board.items

    LauncherRuntime() = default;
    LauncherRuntime(const LauncherRuntime&) = delete;
    LauncherRuntime& operator=(const LauncherRuntime&) = delete;
    ~LauncherRuntime(); // stops watching; the programs go on

    usize index(std::string_view id) const; // ~0: none
    void poll();                            // notices what has ended
};

const char* launcher_state_name(LauncherRuntime::State s);
// What the programs write goes to <log_dir>/<id>.log.
bool launcher_load(LauncherRuntime& l, const std::string& path, const std::string& log_dir,
                   std::string* error);
bool launcher_run(LauncherRuntime& l, usize item, std::string* error);
// Asks windows to close; without one, or with `force`, ends the program with all it started.
bool launcher_stop(LauncherRuntime& l, usize item, bool force, std::string* error);
std::vector<std::string> launcher_log(const LauncherRuntime& l, usize item, usize lines);

} // namespace vf
