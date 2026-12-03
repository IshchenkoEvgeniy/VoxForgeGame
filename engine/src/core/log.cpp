#include "core/log.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>

namespace vf::log {
namespace {

struct State {
    std::mutex mutex;
    FILE* file = nullptr;
    bool console = true;
    Level min_level = Level::Debug;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    std::atomic<u64> tick{0};
    std::string line_buf; // reused under mutex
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

void append_json_string(std::string& out, std::string_view s) {
    out.push_back('"');
    for (char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char esc[8];
                std::snprintf(esc, sizeof(esc), "\\u%04x", c);
                out += esc;
            } else {
                out.push_back(ch); // UTF-8 bytes pass through unchanged
            }
        }
    }
    out.push_back('"');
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
    case Level::Trace: return "trace";
    case Level::Debug: return "debug";
    case Level::Info: return "info";
    case Level::Warn: return "warn";
    case Level::Error: return "error";
    }
    return "info";
}

bool init(const Config& config) {
    State& s = state();
    std::lock_guard lock(s.mutex);
    s.console = config.console;
    s.min_level = config.min_level;
    s.start = std::chrono::steady_clock::now();

    const std::filesystem::path dir(std::u8string_view(reinterpret_cast<const char8_t*>(config.dir.data()),
                                                       config.dir.size()));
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
}

void set_tick(u64 tick) { state().tick.store(tick, std::memory_order_relaxed); }

void write(Level level, std::string_view module, std::string_view file, u32 line, std::string_view msg) {
    State& s = state();
    if (level < s.min_level) {
        return;
    }
    const double t =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - s.start).count();
    const u64 tick = s.tick.load(std::memory_order_relaxed);
    const auto thread_hash = static_cast<u32>(std::hash<std::thread::id>{}(std::this_thread::get_id()));
    file = short_file(file);

    std::lock_guard lock(s.mutex);
    if (s.file) {
        std::string& b = s.line_buf;
        b.clear();
        b += std::format("{{\"t\":{:.6f},\"tick\":{},\"level\":\"{}\",\"module\":", t, tick, level_name(level));
        append_json_string(b, module);
        b += ",\"msg\":";
        append_json_string(b, msg);
        b += ",\"file\":";
        append_json_string(b, file);
        b += std::format(",\"line\":{},\"thread\":{}}}\n", line, thread_hash);
        std::fwrite(b.data(), 1, b.size(), s.file);
        std::fflush(s.file); // low volume; keeps the log complete if the process crashes
    }
    if (s.console) {
        const std::string text = std::format("[{:9.3f}] {:<5} {}: {}\n", t, level_name(level), module, msg);
        FILE* out = level >= Level::Warn ? stderr : stdout;
        std::fwrite(text.data(), 1, text.size(), out);
        std::fflush(out); // keep stdout/stderr interleaving in order
    }
}

} // namespace vf::log
