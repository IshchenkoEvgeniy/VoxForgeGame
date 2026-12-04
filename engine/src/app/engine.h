#pragma once

#include "app/args.h"
#include "app/game_module.h"
#include "app/resources.h"
#include "app/systems.h"
#include "command/commands.h"
#include "core/types.h"
#include "ecs/command_buffer.h"
#include "ecs/world.h"
#include "rpc/server.h"

#include <deque>
#include <string>

namespace vf::platform {
struct Window;
}

namespace vf {
struct PendingCommand {
    std::string name;
    std::string args_json;
};
} // namespace vf

// The engine instance. Declared opaque in vf_api.h; defined here in the global namespace.
// No globals: everything an engine needs hangs off this struct (principle P8).
struct VfEngine {
    vf::LaunchArgs args;
    vf::SystemRegistry systems;
    vf::ResourceRegistry resources;
    vf::ecs::World world;
    vf::ecs::CommandBuffer command_buffer; // commands: direct mode (main thread, between ticks)
    vf::ecs::CommandBuffer phase_buffer;   // systems of the running phase; flushed after it
    vf::CommandRegistry commands;
    vf::CommandJournal journal;
    vf::GameModule game;
    vf::rpc::Server rpc;
    vf::platform::Window* window = nullptr;

    vf::u64 tick = 0;
    float dt = 1.0f / 30.0f;
    vf::u64 world_seed = 0x5EED'0000'0000'0001ull;
    vf::u64 start_ns = 0;

    bool paused = false;
    float speed = 1.0f; // real-time multiplier (ignored with --fast)
    VfResourceId time_resource = 0;

    // Commands submitted by game code; applied at the start of the next tick (bounded queue).
    std::deque<vf::PendingCommand> pending_commands;

    bool registration_open = false; // registration calls are valid only inside game init
    bool in_command = false;        // a command is executing: no hot reload until it returns
    bool quit = false;
};

namespace vf {
int engine_run();

// Runs exactly one simulation tick (also used by sim.step).
void run_tick(VfEngine& e);

constexpr usize kMaxPendingCommands = 4096;
} // namespace vf
