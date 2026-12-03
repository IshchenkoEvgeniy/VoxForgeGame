#pragma once

#include "core/types.h"

#include <format>
#include <string>
#include <string_view>
#include <vector>

// Structured logging: JSON Lines to <dir>/latest.jsonl (machine/AI readable) + human console output.
// The most recent records are also kept in memory for the `log.read` RPC query.
// Cold path only: never log from per-entity / per-voxel loops (docs/rules/performance.md).
namespace vf::log {

enum class Level : u32 { Trace = 0, Debug = 1, Info = 2, Warn = 3, Error = 4 };

struct Config {
    std::string_view dir = "logs";
    bool console = true;
    bool console_to_stderr = false; // true when stdout carries a protocol (RPC over stdio)
    Level min_level = Level::Debug;
};

// Opens <dir>/latest.jsonl; an existing one is rotated to previous.jsonl. Returns false on failure
// (logging then continues to the console only).
bool init(const Config& config);
void shutdown();
void flush();

// Current simulation tick, stamped on every record.
void set_tick(u64 tick);

void write(Level level, std::string_view module, std::string_view file, u32 line, std::string_view msg);

const char* level_name(Level level);
bool parse_level(std::string_view name, Level* out);

struct Record {
    u64 seq;
    Level level;
    std::string module;
    std::string json; // the full JSONL record without the trailing newline
};

struct Filter {
    u64 since_seq = 0; // records with seq >= since_seq
    Level min_level = Level::Trace;
    std::string_view module;   // exact module name, empty = any
    std::string_view contains; // substring of the JSON record, empty = any
    usize limit = 100;         // newest `limit` matching records
};

// Returns the seq the next record will get (pass it as since_seq to poll for new records).
u64 read(const Filter& filter, std::vector<Record>* out);

} // namespace vf::log

#define VF_LOG(level, module, ...)                                                                           \
    ::vf::log::write(level, module, __FILE__, __LINE__, std::format(__VA_ARGS__))
#define VF_DEBUG(module, ...) VF_LOG(::vf::log::Level::Debug, module, __VA_ARGS__)
#define VF_INFO(module, ...)  VF_LOG(::vf::log::Level::Info, module, __VA_ARGS__)
#define VF_WARN(module, ...)  VF_LOG(::vf::log::Level::Warn, module, __VA_ARGS__)
#define VF_ERROR(module, ...) VF_LOG(::vf::log::Level::Error, module, __VA_ARGS__)
