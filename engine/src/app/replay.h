#pragma once

#include "command/commands.h"
#include "core/types.h"

#include <string>
#include <string_view>
#include <vector>

struct VfEngine;

// Plays a command journal again in a fresh engine (--replay; docs/architecture/03, "Реплей"; ADR-084):
// the same commands and the same input between the same ticks. What systems of the game submitted is not
// taken from the journal: the game submits it again. A replay writes no saves and no files of the player.
namespace vf {

struct ReplayEntry {
    enum class Kind : u8 { Command, Submitted, Input };
    Kind kind = Kind::Command;
    u64 run = 0; // ticks the process had run
    std::string source, name;
    std::string args; // Input: the states
};

struct ReplayRuntime {
    std::string path;
    JournalHeader header;
    std::vector<ReplayEntry> entries;
    usize next = 0;
    u64 end_run = 0;       // the last tick of the journal
    bool complete = false; // the journal has its end: the engine that wrote it closed in order
    bool playing = false;
    u64 played = 0, skipped = 0, failed = 0;
    std::string first_failure;
    std::vector<std::string> notes; // why the result may differ
    struct Held {
        std::string name;
        u32 flags = 0;
        f32 x = 0, y = 0;
    };
    std::vector<Held> input; // what differs from "not touched"

    bool on() const { return !path.empty(); } // stays true after the end: still nothing is written
};

[[nodiscard]] bool read_journal(std::string_view path, ReplayRuntime* out, std::string* error);
// The commands that came after the last complete tick; at the end of the journal the engine pauses.
void replay_commands(VfEngine& e);
void replay_input(VfEngine& e); // in a tick, after the actions were published

void apply_pending_commands(VfEngine& e); // engine.cpp: what the game submitted

} // namespace vf
