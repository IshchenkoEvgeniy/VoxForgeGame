#include "core/log.h"

#include "core/json.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>

namespace vf::log {
namespace {

constexpr usize kRingCapacity = 4096;

struct State {
    std::mutex mutex;
    FILE* file = nullptr;
    bool console = true;
    bool console_to_stderr = false;
    Level min_level = Level::Debug;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    std::atomic<u64> tick{0};
    u64 next_seq = 1;
    std::deque<Record> ring; // newest at the back
};

State& state() {
    static State s;
    return s;
}

FILE* open_file(const std::filesystem::path& path) {
#if defined(_WIN32)
    return _wfopen(path.c_str(), L"wb");
#else
    return std::fopen(path.c_str(), "wb");
#endif
}

std::string_view short_file(std::string_view file) {
    // Keep paths repo-relative when possible: ".../engine/src/app/engine.cpp" -> "engine/src/app/engine.cpp"
    for (std::string_view marker : {"engine\\", "engine/", "games\\", "games/", "rust\\", "rust/"}) {
        if (auto pos = file.rfind(marker); pos != std::string_view::npos) {
            return file.substr(pos);
        }
    }
    return file;
}

} // namespace

const char* level_name(Level level) {
    switch (level) {
    case Level::Trace:
        return "trace";
    case Level::Debug:
        return "debug";
    case Level::Info:
        return "info";
    case Level::Warn:
        return "warn";
    case Level::Error:
        return "error";
    }
    return "info";
}

bool parse_level(std::string_view name, Level* out) {
    for (Level l : {Level::Trace, Level::Debug, Level::Info, Level::Warn, Level::Error}) {
        if (name == level_name(l)) {
            *out = l;
            return true;
        }
    }
    return false;
}

bool init(const Config& config) {
    State& s = state();
    std::lock_guard lock(s.mutex);
    s.console = config.console;
    s.console_to_stderr = config.console_to_stderr;
    s.min_level = config.min_level;
    s.start = std::chrono::steady_clock::now();

    const std::filesystem::path dir(
        std::u8string_view(reinterpret_cast<const char8_t*>(config.dir.data()), config.dir.size()));
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const auto latest = dir / "latest.jsonl";
    if (std::filesystem::exists(latest, ec)) {
        std::filesystem::rename(latest, dir / "previous.jsonl", ec);
    }
    s.file = open_file(latest);
    return s.file != nullptr;
}

void shutdown() {
    State& s = state();
    std::lock_guard lock(s.mutex);
    if (s.file) {
        std::fclose(s.file);
        s.file = nullptr;
    }
}

void flush() {
    State& s = state();
    std::lock_guard lock(s.mutex);
    if (s.file) {
        std::fflush(s.file);
    }
    std::fflush(stdout);
    std::fflush(stderr);
}

void set_tick(u64 tick) {
    state().tick.store(tick, std::memory_order_relaxed);
}

void write(Level level, std::string_view module, std::string_view file, u32 line, std::string_view msg) {
    State& s = state();
    if (level < s.min_level) {
        return;
    }
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - s.start).count();
    const u64 tick = s.tick.load(std::memory_order_relaxed);
    const auto thread_hash = static_cast<u32>(std::hash<std::thread::id>{}(std::this_thread::get_id()));
    file = short_file(file);

    std::lock_guard lock(s.mutex);
    const u64 seq = s.next_seq++;
    std::string json = std::format("{{\"seq\":{},\"t\":{:.6f},\"tick\":{},\"level\":\"{}\",\"module\":", seq,
                                   t, tick, level_name(level));
    json_append_escaped(json, module);
    json += ",\"msg\":";
    json_append_escaped(json, msg);
    json += ",\"file\":";
    json_append_escaped(json, file);
    json += std::format(",\"line\":{},\"thread\":{}}}", line, thread_hash);

    if (s.file) {
        std::fwrite(json.data(), 1, json.size(), s.file);
        std::fputc('\n', s.file);
        std::fflush(s.file); // low volume; keeps the log complete if the process crashes
    }
    if (s.console) {
        const std::string text = std::format("[{:9.3f}] {:<5} {}: {}\n", t, level_name(level), module, msg);
        FILE* out = (s.console_to_stderr || level >= Level::Warn) ? stderr : stdout;
        std::fwrite(text.data(), 1, text.size(), out);
        std::fflush(out); // keep stdout/stderr interleaving in order
    }

    s.ring.push_back(Record{seq, level, std::string(module), std::move(json)});
    if (s.ring.size() > kRingCapacity) {
        s.ring.pop_front();
    }
}

u64 read(const Filter& f, std::vector<Record>* out) {
    State& s = state();
    std::lock_guard lock(s.mutex);
    std::vector<const Record*> matches;
    for (auto it = s.ring.rbegin(); it != s.ring.rend() && matches.size() < f.limit; ++it) {
        if (it->seq < f.since_seq) {
            break;
        }
        if (it->level < f.min_level || (!f.module.empty() && it->module != f.module) ||
            (!f.contains.empty() && it->json.find(f.contains) == std::string::npos)) {
            continue;
        }
        matches.push_back(&*it);
    }
    for (auto it = matches.rbegin(); it != matches.rend(); ++it) { // oldest first
        out->push_back(**it);
    }
    return s.next_seq;
}

} // namespace vf::log
