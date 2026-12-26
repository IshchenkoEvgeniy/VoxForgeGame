#pragma once

#include "app/args.h"
#include "app/board_doc.h"
#include "app/boxes.h"
#include "app/content_reload.h"
#include "app/content_tables.h"
#include "app/creatures.h"
#include "app/day.h"
#include "app/entities.h"
#include "app/events.h"
#include "app/game_module.h"
#include "app/game_ui.h"
#include "app/input.h"
#include "app/launcher.h"
#include "app/particles.h"
#include "app/plan_doc.h"
#include "app/player_settings.h"
#include "app/replay.h"
#include "app/resources.h"
#include "app/safe_graphics.h"
#include "app/saves.h"
#include "app/sounds.h"
#include "app/stages_doc.h"
#include "app/stand.h"
#include "app/systems.h"
#include "app/viewport.h"
#include "app/voxels.h"
#include "app/walk.h"
#include "app/weather.h"
#include "app/weather_view.h"
#include "app/wiki_doc.h"
#include "command/commands.h"
#include "core/types.h"
#include "ecs/command_buffer.h"
#include "ecs/world.h"
#include "jobs/pool.h"
#include "model/evaluate.h"
#include "model/session.h"
#include "rpc/server.h"

#include <deque>
#include <string>

namespace vf::platform {
struct Window;
}
namespace vf::editor {
class Editor;
class LauncherWindow;
} // namespace vf::editor
namespace vf::render {
class Renderer;
}

namespace vf {
// Wall-clock durations of recent ticks for profiler.tick_stats and scenario [perf] checks.
// Profiling only: simulation logic never reads it (determinism).
struct TickTimes {
    static constexpr u32 kCapacity = 4096;
    float ms[kCapacity] = {};
    u64 count = 0; // ticks recorded since the last reset (the ring keeps the last kCapacity)
    void push(float v) {
        ms[count % kCapacity] = v;
        ++count;
    }
};
} // namespace vf

// The engine instance. Declared opaque in vf_api.h; defined here in the global namespace.
// No globals: everything an engine needs hangs off this struct (principle P8).
struct VfEngine {
    vf::LaunchArgs args;
    vf::SystemRegistry systems;
    vf::ResourceRegistry resources;
    vf::ContentTables content; // rows of the game from its packs: items, recipes (docs/architecture/08)
    vf::EventRegistry events;
    vf::ecs::World world;
    vf::ecs::CommandBuffer command_buffer; // commands: direct mode (main thread, between ticks)
    vf::CommandRegistry commands;
    vf::ContentRuntime packs;      // the content packs and what watches them
    vf::VoxelRuntime voxels;       // voxel types, channels, chunks (docs/architecture/04)
    vf::CreatureRuntime creatures; // what they have in mind is in core:mind (docs/architecture/06)
    vf::EntityRuntime entities;    // entities in the world: models, search, sleep (docs/architecture/03)
    vf::jobs::Pool jobs;           // tick systems and background jobs (docs/architecture/07)
    vf::model::Session models;     // open voxel model documents (editor core, docs/architecture/11)
    vf::model::BackgroundEvaluator modifiers; // modifier results of the model in the window
    vf::BlocksRuntime blocks;
    vf::LauncherRuntime launcher; // --launcher: programs of the project (launcher.* commands)
    vf::PlanRuntime plan;         // the open project plan (plan.* commands, the Plan page)
    vf::BoardRuntime board;       // the open board of the content (board.* commands, its page)
    vf::StagesRuntime stages;     // the open stages of the game (stages.* commands, their page)
    vf::WikiRuntime wiki;         // the open encyclopedia (wiki.* commands, the Encyclopedia page)
    vf::BoxRuntime boxes; // the box model being edited (box.* commands)                 // block families and
                          // the test stand (chapter 11)
    std::string command_source; // source and name of the executing native command (model history)
    std::string command_name;
    vf::u32 command_depth = 0; // native commands that are running: a command inside of one is "nested"
    vf::InputRuntime input;    // actions and modes of the game (docs/architecture/10)
    vf::CommandJournal journal;
    vf::ReplayRuntime replay; // --replay: a journal is played again
    vf::GameModule game;
    vf::rpc::Server rpc;
    vf::platform::Window* window = nullptr;
    // Windowed: the viewport renderer. Headless: created on first GPU use (gpu.info, screenshots).
    vf::render::Renderer* renderer = nullptr;
    // --editor with a window: the editor interface (panels around the viewport, phase 3 E2).
    vf::editor::Editor* editor = nullptr;
    vf::editor::LauncherWindow* launcher_window = nullptr; // --launcher with a window
    vf::WalkRuntime walk;                                  // who goes where (docs/architecture/06)
    vf::SoundRuntime sounds;                               // docs/architecture/12-audio.md
    vf::WeatherRuntime weather;                            // docs/architecture/06, "Погода"
    vf::SavesRuntime saves;                                // the worlds of the player (docs/architecture/08)
    vf::AirView air;                                       // what of it is seen and heard
    vf::ParticleRuntime particles;                         // docs/architecture/05, "Частицы"
    vf::UiRuntime ui;                                      // screens of the game (docs/architecture/10)
    vf::SafeGraphics graphics;   // the picture is a simple one after the card failed
    vf::PictureSettings picture; // of the player (view.settings)
    vf::ViewState view;          // camera and overlays of the model viewport (window and screenshots)

    vf::u64 tick = 0;
    bool tick_open = false; // `tick` has begun, its systems have not run yet: commands of the game
    vf::u64 ticks_run = 0;  // by this process; `tick` belongs to the world and changes with world.load
    float dt = 1.0f / 30.0f;
    vf::u64 world_seed = 0x5EED'0000'0000'0001ull;
    vf::u64 start_ns = 0;
    vf::TickTimes tick_times;

    bool paused = false;
    float speed = 1.0f; // real-time multiplier (ignored with --fast)
    VfResourceId time_resource = 0, day_resource = 0;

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
void update_time_resource(VfEngine& e); // core:time

constexpr usize kMaxPendingCommands = 4096;
} // namespace vf
