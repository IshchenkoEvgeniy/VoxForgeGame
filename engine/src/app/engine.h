#pragma once

#include "app/args.h"
#include "app/game_module.h"
#include "app/systems.h"
#include "core/types.h"

namespace vf::platform {
struct Window;
}

// The engine instance. Declared opaque in vf_api.h; defined here in the global namespace.
// No globals: everything an engine needs hangs off this struct (principle P8).
struct VfEngine {
    vf::LaunchArgs args;
    vf::SystemRegistry systems;
    vf::GameModule game;
    vf::platform::Window* window = nullptr;

    vf::u64 tick = 0;
    float dt = 1.0f / 30.0f;
    vf::u64 world_seed = 0x5EED'0000'0000'0001ull;
    bool registration_open = false; // registration calls are valid only inside game init
    bool quit = false;
};

namespace vf {
int engine_run();
}
