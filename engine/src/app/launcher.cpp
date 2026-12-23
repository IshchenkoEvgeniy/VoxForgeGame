#include "app/launcher.h"

#include "platform/platform.h"

#include <format>

namespace vf {

using State = LauncherRuntime::State;

LauncherRuntime::~LauncherRuntime() {
    for (Run& r : runs) {
        platform::process_release(r.process);
    }
}

usize LauncherRuntime::index(std::string_view id) const {
    for (usize i = 0; i < board.items.size(); ++i) {
        if (board.items[i].id == id) {
            return i;
        }
    }
    return ~usize{0};
}

void LauncherRuntime::poll() {
    for (Run& r : runs) {
        if (r.process && platform::process_ended(r.process, &r.exit_code)) {
            platform::process_release(r.process);
            r.process = nullptr;
            r.ended_ns = platform::now_ns();
            r.state = r.state == State::Stopped ? State::Stopped
                      : r.exit_code == 0        ? State::Done
                                                : State::Failed;
        }
    }
}

const char* launcher_state_name(State s) {
    constexpr const char* kNames[] = {"idle", "running", "done", "failed", "stopped"};
    return kNames[static_cast<usize>(s)];
}

bool launcher_load(LauncherRuntime& l, const std::string& path, const std::string& log_dir,
                   std::string* error) {
    std::string text;
    launcher::Board board;
    const std::string full = platform::path_absolute(path);
    if (!platform::file_read_all(full, &text, 1 << 20, error) ||
        !launcher::parse_board(text, path, &board, error)) {
        return false;
    }
    l.path = full;
    l.folder = platform::path_parent(full);
    l.board = std::move(board);
    l.runs.resize(l.board.items.size());
    for (usize i = 0; i < l.runs.size(); ++i) {
        l.runs[i].log_path = std::format("{}/{}.log", platform::path_absolute(log_dir), l.board.items[i].id);
    }
    l.open = true;
    return true;
}

bool launcher_run(LauncherRuntime& l, usize item, std::string* error) {
    l.poll();
    const launcher::Item& it = l.board.items[item];
    LauncherRuntime::Run& r = l.runs[item];
    if (!it.open.empty()) {
        return platform::open_with_system(platform::path_absolute(l.folder + "/" + it.open), error);
    }
    if (r.process) {
        *error = std::format("'{}' is running already", it.id);
        return false;
    }
    for (usize i = 0; i < l.runs.size() && !it.alone.empty(); ++i) {
        if (l.runs[i].process && l.board.items[i].alone == it.alone) {
            *error = std::format("wait for '{}' to end or stop it: they would disturb each other",
                                 l.board.items[i].id);
            return false;
        }
    }
    const std::string cwd = platform::path_absolute(l.folder + "/" + it.cwd);
    r.process = platform::process_start(it.command, cwd, r.log_path, error);
    r.exit_code = 0;
    r.asked_ns = r.ended_ns = 0;
    r.started_ns = platform::now_ns();
    r.state = r.process ? State::Running : State::Failed;
    if (!r.process) {
        r.ended_ns = r.started_ns;
        r.exit_code = -1;
        std::string ignored;
        (void)platform::file_write_atomic(r.log_path, *error + "\n", &ignored); // the window shows the log
    }
    return r.process != nullptr;
}

bool launcher_stop(LauncherRuntime& l, usize item, bool force, std::string* error) {
    l.poll();
    LauncherRuntime::Run& r = l.runs[item];
    if (!r.process) {
        *error = std::format("'{}' is not running", l.board.items[item].id);
        return false;
    }
    if (!force && l.board.items[item].window && platform::process_ask_to_close(r.process) != 0) {
        r.asked_ns = platform::now_ns(); // it may ask about unsaved work, or refuse
        return true;
    }
    r.state = State::Stopped;
    platform::process_end_all(r.process);
    return true;
}

std::vector<std::string> launcher_log(const LauncherRuntime& l, usize item, usize lines) {
    std::string text;
    bool cut = false;
    if (l.runs[item].state == State::Idle || // of an earlier session
        !platform::file_read_tail(l.runs[item].log_path, 256 << 10, &text, &cut)) {
        return {};
    }
    return launcher::log_lines(text, lines, cut);
}

} // namespace vf
