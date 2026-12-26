#pragma once

#include "vf/vf_api.h"

#include "core/json.h"
#include "core/types.h"
#include "reflect/reflect.h"

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

struct VfEngine;
struct yyjson_val;

// Command & query registry: the single entry point for changing or inspecting the engine from the
// outside (console, RPC, MCP, scenarios, the game itself). docs/architecture/09-ai-integration.md
namespace vf {

enum class CmdKind : u32 {
    Command = VF_CMD_KIND_COMMAND, // mutates the world; journaled; applied between ticks
    Query = VF_CMD_KIND_QUERY,     // read-only
    Control = 100,                 // engine control (pause, step, reload); not part of world state
};
const char* cmd_kind_name(CmdKind kind);

// Built-in commands implemented in C++ take raw JSON params and describe them with a JSON Schema.
using NativeHandler = VfResult (*)(VfEngine& e, yyjson_val* params, JsonWriter& out, std::string* error);

struct CommandEntry {
    std::string name;
    CmdKind kind = CmdKind::Query;
    u32 flags = 0;
    u32 cost = VF_COST_CHEAP;
    std::string doc;
    std::string example_json;
    u32 owner = 0; // kOwnerEngine / kOwnerGame

    NativeHandler native = nullptr;
    std::string params_schema; // native: hand-written JSON Schema

    reflect::TypeInfo args; // game: schema of the args struct
    VfCmdValidateFn validate = nullptr;
    VfCmdApplyFn apply = nullptr;
    void* user = nullptr;
};

struct NativeCommandDesc {
    const char* name;
    CmdKind kind;
    u32 flags;
    const char* doc;
    const char* params_schema; // JSON Schema of params ("{}" style object schema)
    NativeHandler handler;
};

class CommandRegistry {
  public:
    void add_native(const NativeCommandDesc& d);
    VfResult add_game(const VfCommandDesc& desc, u32 owner, std::string* error);
    void remove_owner(u32 owner);

    const CommandEntry* find(std::string_view name) const;
    const std::vector<CommandEntry>& all() const { return m_entries; }
    std::vector<std::string> suggest(std::string_view name) const; // similar names for typos

    void write_schema(const CommandEntry& c, JsonWriter& out) const;

  private:
    std::vector<CommandEntry> m_entries;
};

struct JournalHeader {
    u64 seed = 0;
    u32 tick_rate = 0;
    std::string game;
    std::vector<std::string> content;
};

// Append-only journal of executed commands and input (<log_dir>/commands.jsonl). --replay plays it
// (docs/architecture/03-ecs-and-simulation.md, "Реплей").
class CommandJournal {
  public:
    struct When {
        u64 run = 0;          // ticks of this process: unlike `tick` it never goes back (world.load)
        u64 tick = 0;         // of the world
        bool nested = false;  // done by the command that is recorded after it
        bool between = false; // submitted by the game, applied while a menu stops the ticks
    };
    bool open(std::string_view dir, std::string_view file = "commands.jsonl");
    void begin(const JournalHeader& header); // first line: what a replay starts with
    void close(u64 run);
    void record(const When& when, std::string_view source, std::string_view name, std::string_view args_json);
    // What the actions of the game were in this tick; written only when something changed.
    void input(u64 run, const std::vector<VfActionState>& states);

  private:
    void put(std::string& line, bool flush);
    FILE* m_file = nullptr;
    u64 m_seq = 0;
    std::string m_input, m_line; // the last states as written; a buffer
};

// Params as compact JSON ("{}" for none): the command journal and model history keep them.
std::string params_to_json(yyjson_val* params);

// Executes `name` with JSON params. Runs on the main thread between ticks. On failure returns the
// error code and fills *error.
VfResult execute_command(VfEngine& e, std::string_view source, std::string_view name, yyjson_val* params,
                         JsonWriter& out, std::string* error);

void register_builtin_commands(VfEngine& e);   // builtin.cpp
void register_ecs_commands(VfEngine& e);       // builtin_ecs.cpp
void register_entity_commands(VfEngine& e);    // builtin_entity.cpp
void register_physics_commands(VfEngine& e);   // builtin_physics.cpp
void register_nav_commands(VfEngine& e);       // nav.* (builtin_nav.cpp)
void register_day_commands(VfEngine& e);       // world.time (builtin_day.cpp)
void register_content_commands(VfEngine& e);   // content.reload, .check, .packs (builtin_content.cpp)
void register_creature_commands(VfEngine& e);  // creature.* (builtin_creature.cpp)
void register_particle_commands(VfEngine& e);  // particles.* (builtin_particles.cpp)
void register_fluid_commands(VfEngine& e);     // world.fluids (builtin_fluids.cpp)
void register_audio_commands(VfEngine& e);     // audio.* (builtin_audio.cpp)
void register_saves_commands(VfEngine& e);     // saves.* (builtin_saves.cpp)
void register_ui_commands(VfEngine& e);        // ui.* (builtin_ui.cpp)
void register_input_commands(VfEngine& e);     // actions, modes, resource.reload (builtin_input.cpp)
void register_model_commands(VfEngine& e);     // builtin_model.cpp
void register_modifier_commands(VfEngine& e);  // builtin_modifier.cpp
void register_rig_commands(VfEngine& e);       // bones, poses, clips, references (builtin_rig.cpp)
void register_generate_commands(VfEngine& e);  // sculpt, generators, colouring (builtin_generate.cpp)
void register_view_commands(VfEngine& e);      // builtin_view.cpp
void register_render_commands(VfEngine& e);    // pictures, GIFs, icons (builtin_render.cpp)
void register_box_commands(VfEngine& e);       // block models of boxes, textures (builtin_box.cpp)
void register_plan_commands(VfEngine& e);      // the project plan (builtin_plan.cpp)
void register_board_commands(VfEngine& e);     // rows of the content on a map (builtin_board.cpp)
void register_stages_commands(VfEngine& e);    // the stages of the game (builtin_stages.cpp)
void register_wiki_commands(VfEngine& e);      // the encyclopedia of the project (builtin_wiki.cpp)
void register_launcher_commands(VfEngine& e);  // programs of the project (builtin_launcher.cpp)
void register_blocks_commands(VfEngine& e);    // shapes, block families, the stand (builtin_blocks.cpp)
void register_world_commands(VfEngine& e);     // builtin_world.cpp
void register_blueprint_commands(VfEngine& e); // builtin_blueprint.cpp
void register_weather_commands(VfEngine& e);   // builtin_weather.cpp

} // namespace vf

// Opaque contexts from vf_api.h.
struct VfJsonWriter {
    vf::JsonWriter json;
    VfEngine* engine = nullptr; // for json_component (component schemas)
};
