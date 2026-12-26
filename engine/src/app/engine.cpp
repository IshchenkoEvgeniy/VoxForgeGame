#include "app/engine.h"

#include "api/engine_api.h"
#include "app/packaged.h"
#include "core/assert.h"
#include "core/json.h"
#include "core/log.h"
#include "core/profiler.h"
#include "editor/editor.h"
#include "editor/launcher_window.h"
#include "platform/crash.h"
#include "platform/net.h"
#include "platform/platform.h"
#include "platform/window.h"
#include "render/renderer.h"
#include "ui/i18n.h"

#include <cmath>
#include <cstddef>
#include <cstdio>
#include <filesystem>
#include <format>
#include <memory>
#include <yyjson.h>

namespace vf {
namespace {

constexpr int kMaxTicksPerFrame = 8;            // beyond this the game slows down instead of spiralling
constexpr usize kMaxRpcRequestsPerFrame = 64;   // bounded work per loop iteration (golden rule 6)
constexpr u64 kLauncherFrameNs = 30'000'000ull; // about 30 frames a second are enough for buttons
constexpr u64 kRpcPollNs = 2'000'000ull;        // headless: wake at least this often to answer RPC
#if defined(VF_DEV)
constexpr bool kGpuValidation = true; // Vulkan validation layers, when the Vulkan SDK is installed
#else
constexpr bool kGpuValidation = false;
#endif

constexpr VfPhaseId kPhases[] = {VF_PHASE_BEGIN_TICK, VF_PHASE_PRE_TICK,     VF_PHASE_TICK,
                                 VF_PHASE_POST_TICK,  VF_PHASE_WORLD_UPDATE, VF_PHASE_END_TICK};

// ---- core:time resource ----

constexpr VfStr lit(const char* s, usize n) {
    return VfStr{s, n};
}
#define VF_LIT(s) lit(s, sizeof(s) - 1)

const VfFieldDesc kTimeFields[] = {
    {VF_LIT("tick"),
     VF_FIELD_TICK,
     offsetof(VfSimTime, tick),
     1,
     0,
     VF_LIT("last completed tick"),
     {},
     {},
     nullptr,
     nullptr},
    {VF_LIT("dt"),
     VF_FIELD_F32,
     offsetof(VfSimTime, dt),
     1,
     0,
     VF_LIT("fixed tick duration, seconds"),
     {},
     {},
     nullptr,
     nullptr},
    {VF_LIT("speed"),
     VF_FIELD_F32,
     offsetof(VfSimTime, speed),
     1,
     0,
     VF_LIT("real-time speed multiplier"),
     {},
     {},
     nullptr,
     nullptr},
    {VF_LIT("paused"),
     VF_FIELD_U32,
     offsetof(VfSimTime, paused),
     1,
     0,
     VF_LIT("1 when paused"),
     {},
     {},
     nullptr,
     nullptr},
    {VF_LIT("tick_rate"),
     VF_FIELD_U32,
     offsetof(VfSimTime, tick_rate),
     1,
     0,
     VF_LIT("ticks per second at speed 1"),
     {},
     {},
     nullptr,
     nullptr},
};

void register_engine_resources(VfEngine& e) {
    VfTypeDesc desc{};
    desc.struct_size = sizeof(VfTypeDesc);
    desc.name = VF_LIT(VF_RESOURCE_SIM_TIME);
    desc.version = 1;
    desc.flags = VF_TYPE_FLAG_NO_SAVE;
    desc.size = sizeof(VfSimTime);
    desc.align = alignof(VfSimTime);
    desc.fields = kTimeFields;
    desc.field_count = static_cast<u32>(std::size(kTimeFields));
    desc.doc = VF_LIT("Simulation time (engine-owned, read-only for games).");
    std::string error;
    VF_VERIFY(e.resources.add(desc, nullptr, &e.time_resource, &error) == VF_OK,
              "core:time registration failed");
    register_day(e);
    register_weather(e);
    register_saves(e);
}

} // namespace

void update_time_resource(VfEngine& e) {
    ResourceEntry* r = e.resources.get(e.time_resource);
    if (!r) {
        return; // tests without it
    }
    auto* t = static_cast<VfSimTime*>(r->data);
    t->tick = e.tick;
    t->dt = e.dt;
    t->speed = e.speed;
    t->paused = e.paused ? 1u : 0u;
    t->tick_rate = e.args.tick_rate;
}

// ---- pending commands submitted by game code ----

void apply_pending_commands(VfEngine& e) {
    // Only commands queued before this tick: commands submitted while applying wait for the next one.
    for (usize n = e.pending_commands.size(); n > 0 && !e.pending_commands.empty(); --n) {
        PendingCommand pc = std::move(e.pending_commands.front());
        e.pending_commands.pop_front();
        yyjson_doc* doc = yyjson_read(pc.args_json.data(), pc.args_json.size(), 0);
        if (!doc) {
            VF_ERROR("command", "submitted command '{}' has invalid JSON args", pc.name);
            continue;
        }
        JsonWriter out;
        std::string error;
        if (execute_command(e, "game", pc.name, yyjson_doc_get_root(doc), out, &error) != VF_OK) {
            VF_WARN("command", "submitted command '{}' failed: {}", pc.name, error);
        }
        yyjson_doc_free(doc);
    }
}

namespace {

// ---- RPC ----

std::filesystem::path to_path(std::string_view s) {
    return std::filesystem::path(std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

bool write_rpc_file(const VfEngine& e, const std::string& token, std::string* error) {
    const std::filesystem::path path = to_path(e.args.rpc_file);
    std::error_code ec;
    if (path.has_parent_path()) {
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    JsonWriter w;
    w.begin_object();
    w.key("port");
    w.u64(e.rpc.port());
    w.key("token");
    w.string(token);
    w.key("pid");
    w.u64(platform::process_id());
    w.key("log_dir");
    const std::u8string log_dir = std::filesystem::absolute(to_path(e.args.log_dir), ec).u8string();
    w.string(std::string_view(reinterpret_cast<const char*>(log_dir.data()), log_dir.size()));
    w.end_object();

    std::filesystem::path tmp = path;
    tmp += ".tmp";
    FILE* f = _wfopen(tmp.c_str(), L"wb");
    if (!f) {
        *error = "cannot write " + e.args.rpc_file;
        return false;
    }
    std::fwrite(w.str().data(), 1, w.str().size(), f);
    std::fclose(f);
    std::filesystem::rename(tmp, path, ec); // atomic replace: clients never see a partial file
    if (ec) {
        *error = "cannot write " + e.args.rpc_file + ": " + ec.message();
        return false;
    }
    return true;
}

bool start_rpc(VfEngine& e, std::string* error) {
    switch (e.args.rpc) {
    case LaunchArgs::RpcMode::Off:
        return true;
    case LaunchArgs::RpcMode::Stdio:
        VF_INFO("rpc", "JSON-RPC on stdin/stdout (one message per line)");
        return e.rpc.start_stdio(error);
    case LaunchArgs::RpcMode::Tcp: {
        u8 bytes[16];
        if (!platform::net::random_bytes(bytes, sizeof(bytes))) {
            *error = "cannot generate RPC token";
            return false;
        }
        std::string token;
        for (u8 b : bytes) {
            token += std::format("{:02x}", b);
        }
        if (!e.rpc.start_tcp(e.args.rpc_port, token, error) || !write_rpc_file(e, token, error)) {
            return false;
        }
        VF_INFO("rpc", "JSON-RPC on 127.0.0.1:{} (token in {})", e.rpc.port(), e.args.rpc_file);
        return true;
    }
    }
    return true;
}

// --editor [file]: the model to edit becomes the active document (opened like model.open or
// model.import would, so the command journal shows it).
bool start_editor(VfEngine& e, std::string* error) {
    const std::string& file = e.args.editor_file;
    const bool vox = file.size() > 4 && file.compare(file.size() - 4, 4, ".vox") == 0;
    const std::string_view name(file);
    const char* command = file.empty()                         ? "model.new"
                          : vox                                ? "model.import"
                          : name.ends_with(blocks::kBenchExt)  ? "bench.open"
                          : name.ends_with(blocks::kFamilyExt) ? "family.open"
                          : name.ends_with(plan::kPlanExt)     ? "plan.open"
                          : name.ends_with(wiki::kWikiExt)     ? "wiki.open"
                          : name.ends_with(board::kBoardExt)   ? "board.open"
                          : name.ends_with(stages::kStagesExt) ? "stages.open"
                          : name.ends_with(".vfmodel.toml")    ? "model.open"
                          : name.ends_with(".toml") || name.ends_with(".bbmodel") || name.ends_with(".json")
                              ? "box.open"
                              : "model.open";
    JsonWriter params;
    params.begin_object();
    if (!file.empty()) {
        params.key("path");
        params.string(file);
    }
    params.end_object();
    const std::string& text = params.str();
    yyjson_doc* doc = yyjson_read(text.data(), text.size(), 0);
    JsonWriter out;
    const VfResult r = execute_command(e, "user", command, yyjson_doc_get_root(doc), out, error);
    yyjson_doc_free(doc);
    if (r != VF_OK) {
        *error = std::format("--editor: {} failed: {}", command, *error);
        return false;
    }
    e.plan.shown = name.ends_with(plan::kPlanExt); // these have their own pages
    e.wiki.shown = name.ends_with(wiki::kWikiExt);
    e.board.shown = name.ends_with(board::kBoardExt);
    e.stages.shown = name.ends_with(stages::kStagesExt);
    if (name.ends_with(blocks::kFamilyExt)) { // a family is shown on the stand
        JsonWriter ignored;
        if (execute_command(e, "user", "bench.layout", nullptr, ignored, error) != VF_OK) {
            VF_WARN("editor", "bench.layout: {}", *error);
        }
    }
    VF_INFO("editor", "editing {}", file.empty() ? std::string("a new model") : file);
    if (e.window) { // headless --editor only opens the model (agents work through commands)
        e.editor = new editor::Editor();
        if (!e.editor->init(e, error)) {
            delete e.editor;
            e.editor = nullptr;
            *error = "editor interface: " + *error;
            return false;
        }
    }
    return true;
}

bool start_launcher(VfEngine& e, std::string* error) {
    if (!launcher_load(e.launcher, e.args.launcher, e.args.log_dir, error)) {
        return false;
    }
    e.paused = true; // there is nothing to simulate
    VF_INFO("launcher", "{}: {} items", e.launcher.path, e.launcher.board.items.size());
    if (e.window) {
        platform::window_set_title(e.window, e.launcher.board.title.c_str());
        e.launcher_window = new editor::LauncherWindow();
        if (!e.launcher_window->init(e, error)) {
            delete e.launcher_window;
            e.launcher_window = nullptr;
            *error = "launcher window: " + *error;
            return false;
        }
    }
    return true;
}

void stop_rpc(VfEngine& e) {
    if (e.args.rpc == LaunchArgs::RpcMode::Tcp && e.rpc.port() != 0) {
        std::error_code ec;
        std::filesystem::remove(to_path(e.args.rpc_file), ec);
    }
    e.rpc.stop();
}

// ---- main loop ----

// --world: the terrain grows around the camera. Through commands, so the journal has it all.
bool open_world(VfEngine& e, std::string* error) {
    const std::string params = std::format(R"({{"terrain":"{}"}})", e.args.world); // the seed is --seed
    yyjson_doc* doc = yyjson_read(params.data(), params.size(), 0);
    JsonWriter out;
    const VfResult r =
        execute_command(e, "user", "world.create", doc ? yyjson_doc_get_root(doc) : nullptr, out, error);
    yyjson_doc_free(doc);
    return r == VF_OK;
}

bool start_command(VfEngine& e, std::string* error) {
    const std::string& s = e.args.start;
    const usize space = s.find(' ');
    const std::string params = space == std::string::npos ? "{}" : s.substr(space + 1);
    yyjson_doc* doc = yyjson_read(params.data(), params.size(), 0);
    if (!doc) {
        *error = std::format("'{}' is no JSON", params);
        return false;
    }
    JsonWriter out;
    const VfResult r = execute_command(e, "user", s.substr(0, space), yyjson_doc_get_root(doc), out, error);
    yyjson_doc_free(doc);
    return r == VF_OK;
}

void follow_camera(VfEngine& e) {
    constexpr const char* kName = "camera";
    constexpr i32 kRadius = 12, kHeight = 4;
    const bool started = e.view.world_framed;
    const render::Vec3 at = !started     ? render::Vec3{0, 48, 0}
                            : e.view.fly ? e.view.camera.eye()
                                         : e.view.camera.target;
    const auto chunk = [](f32 v) { return static_cast<i32>(std::floor(std::clamp(v, -1e6f, 1e6f) / 32.0f)); };
    const IVec3 c{chunk(at.x), chunk(at.y), chunk(at.z)};
    for (const worldgen::Interest& s : e.voxels.streamer.sources()) {
        if (s.name == kName && world::VoxelWorld::chunk_of(s.pos) == c) {
            return;
        }
    }
    const std::string params =
        std::format(R"({{"name":"{}","pos":[{},{},{}],"radius":{},"height":{}}})", kName, c.x * 32 + 16,
                    c.y * 32 + 16, c.z * 32 + 16, kRadius, kHeight);
    yyjson_doc* doc = yyjson_read(params.data(), params.size(), 0);
    JsonWriter out;
    std::string error;
    if (execute_command(e, "user", "world.interest.set", doc ? yyjson_doc_get_root(doc) : nullptr, out,
                        &error) != VF_OK) {
        VF_WARN("engine", "--world: {}", error);
        e.args.world.clear(); // once
    }
    yyjson_doc_free(doc);
}

int run_loop(VfEngine& e) {
    const bool rpc_on = e.args.rpc != LaunchArgs::RpcMode::Off;
    const u64 start = platform::now_ns();
    u64 prev = start;
    u64 accumulator = 0;
    u64 title_time = start;
    u64 title_tick = 0;
    u64 title_frames = 0;
    u64 frame_due = 0; // the next one, with a limit of frames

    while (!e.quit) {
        if (platform::interrupt_requested()) {
            VF_INFO("engine", "interrupt requested");
            break;
        }
        platform::WindowEvents events;
        if (e.window) {
            platform::window_poll(e.window, &events);
            if (events.resized) {
                e.renderer->resized();
            }
            if (e.editor) {
                if (events.quit_requested) {
                    e.editor->request_quit(e); // asks about unsaved models
                }
                if (e.editor->quit()) {
                    VF_INFO("engine", "editor closed");
                    break;
                }
            } else if (e.launcher_window) {
                if (events.quit_requested) {
                    VF_INFO("engine", "launcher closed");
                    break;
                }
            } else if (e.replay.playing) { // the input comes from the journal
                for (u32 i = 0; i < events.key_count; ++i) {
                    events.quit_requested |= events.keys[i].key == platform::Key::Escape;
                }
                if (events.quit_requested) {
                    VF_INFO("engine", "window closed");
                    break;
                }
            } else if (!e.input.stack().empty()) {    // the game plays: the viewer keeps its hands off
                bool escape = capture_key(e, events); // the player chooses a key: nobody else hears it
                if (!escape) {
                    feed_game_ui(e, events);
                    escape = feed_window(e, events);
                }
                for (u32 i = 0; i < events.key_count; ++i) {
                    events.quit_requested |= !escape && events.keys[i].key == platform::Key::Escape;
                }
                if (events.quit_requested) {
                    VF_INFO("engine", "window closed");
                    break;
                }
            } else {
                feed_window(e, events);
                if (e.renderer->ready()) {
                    viewport_input(e, events, static_cast<f32>(e.renderer->height()));
                }
                for (u32 i = 0; i < events.key_count; ++i) {
                    events.quit_requested |= events.keys[i].key == platform::Key::Escape;
                }
                if (events.quit_requested) {
                    VF_INFO("engine", "window closed");
                    break;
                }
            }
        }
        if (e.window && !e.editor && !e.launcher_window) {
            platform::window_capture_mouse(e.window, e.input.captures_mouse());
        }
        poll_world_save(e, false);
        if (rpc_on) {
            rpc::process_requests(e, e.rpc, kMaxRpcRequestsPerFrame); // between ticks
            update_time_resource(e);
        }
        watch_content(e);
        if (e.input.paused() && !e.replay.playing) {
            apply_pending_commands(e); // no tick comes to do it: menus of the game would not answer
        }

        const u64 tick_ns = static_cast<u64>(1e9 / (static_cast<double>(e.args.tick_rate) * e.speed));
        const u64 now = platform::now_ns();
        accumulator += now - prev;
        prev = now;

        if (e.paused || e.input.paused()) {
            accumulator = 0;
        } else {
            for (int n = 0; !e.quit && (e.args.fast || accumulator >= tick_ns); ++n) {
                if (n == kMaxTicksPerFrame) {
                    if (!e.args.fast) {
                        accumulator = 0; // drop the backlog: simulation slows down (DF-style)
                    }
                    break;
                }
                if (!e.args.fast) {
                    accumulator -= tick_ns;
                }
                run_tick(e);
            }
        }
        update_sounds(e);
        if (e.args.max_seconds > 0.0 &&
            static_cast<double>(platform::now_ns() - start) / 1e9 >= e.args.max_seconds) {
            VF_INFO("engine", "reached --max-seconds {}", e.args.max_seconds);
            e.quit = true;
        }

        if (e.window) {
            VF_PROFILE_SCOPE("present");
            render::Overlay overlay;
            if (e.editor) {
                e.editor->frame(e, events); // panels, hotkeys; the viewport gets the rest of the input
                overlay = e.editor->overlay();
            } else if (e.launcher_window) {
                e.launcher_window->frame(e);
                overlay = e.launcher_window->overlay();
                platform::sleep_ns(kLauncherFrameNs); // the GPU belongs to what it started
            } else if (e.ui.ui && e.renderer->width() != 0 && e.renderer->height() != 0) {
                update_game_ui(e, e.renderer->width(), e.renderer->height());
                overlay = e.ui.ui->overlay(*e.renderer); // before the scene: it may render pictures
            }
            model::Document* shown = e.models.active();
            e.modifiers.update(shown ? &shown->model : nullptr, shown ? shown->id : 0, e.jobs);
            if (!e.args.world.empty() && e.view.world) {
                follow_camera(e);
            }
            // Between two ticks the picture lies between their states.
            e.view.tick_part =
                e.paused || e.input.paused() || e.args.fast
                    ? 1.0f
                    : std::min(1.0f, static_cast<f32>(accumulator) / static_cast<f32>(tick_ns));
            render::Scene scene = viewport_scene(e, false);
            if (!e.renderer->frame(scene, overlay.record ? &overlay : nullptr)) {
                platform::sleep_ns(kRpcPollNs); // minimised: nothing to draw, don't spin
                if (e.renderer->lost()) {
                    VF_ERROR("render", "the graphics card was lost ({}): the window closes",
                             e.renderer->info().device_name);
                    lose_graphics(e);
                    const std::string report = platform::crash_report("the graphics card was lost");
                    VF_ERROR("render", "report: {}", report);
                    e.quit = true;
                }
            }
            if (e.picture.max_fps != 0 && !e.editor && !e.launcher_window) {
                const u64 frame_ns = 1'000'000'000ull / e.picture.max_fps, done = platform::now_ns();
                if (done < frame_due) {
                    platform::sleep_ns(frame_due - done);
                }
                frame_due = std::max(frame_due + frame_ns, done); // a slow frame is not caught up with
            }
            const u64 t = platform::now_ns();
            if (!e.launcher_window && t - title_time >= 500'000'000ull) {
                const double tps = static_cast<double>(e.ticks_run - title_tick) /
                                   (static_cast<double>(t - title_time) / 1e9);
                const u64 frames = e.renderer->stats().frames;
                const double fps =
                    static_cast<double>(frames - title_frames) / (static_cast<double>(t - title_time) / 1e9);
                title_frames = frames;
                const model::Document* doc = e.models.active();
                const std::string title =
                    e.args.editor && doc ? std::format("VoxForge editor — {}{} — {:.0f} FPS", doc->model.name,
                                                       doc->dirty ? "*" : "", fps)
                                         : std::format("VoxForge — {} — tick {} — {:.1f} TPS — {:.0f} FPS{}",
                                                       e.game.loaded() ? e.game.name() : "no game", e.tick,
                                                       tps, fps, e.paused ? " — paused" : "");
                platform::window_set_title(e.window, title.c_str());
                title_time = t;
                title_tick = e.ticks_run;
            }
        } else if (e.paused || e.input.paused()) {
            platform::sleep_ns(kRpcPollNs);
        } else if (!e.args.fast && accumulator < tick_ns) {
            u64 wait = tick_ns - accumulator;
            if (rpc_on && wait > kRpcPollNs) {
                wait = kRpcPollNs;
            }
            platform::sleep_ns(wait);
        }
        VF_PROFILE_FRAME();
    }
    return 0;
}

} // namespace

__declspec(noinline) void
crash_now() { // --crash-at: a real access violation, not an exit that looks like one
    VF_WARN("engine", "--crash-at: crashing");
    volatile int* nowhere = nullptr;
    *nowhere = 1;
}

void run_tick(VfEngine& e) {
    VF_PROFILE_SCOPE("tick");
    const u64 t0 = platform::now_ns(); // profiling only (profiler.tick_stats)
    ++e.tick;
    ++e.ticks_run;
    platform::crash_run(e.ticks_run);
    if (e.args.crash_at != 0 && e.ticks_run == e.args.crash_at) {
        crash_now();
    }
    log::set_tick(e.tick);
    update_time_resource(e);
    run_day(e);
    e.events.begin_tick(e.tick); // events live two ticks
    run_weather(e);
    e.tick_open = true;
    apply_pending_commands(e);
    e.tick_open = false;
    e.input.publish(); // the actions of this tick
    replay_input(e);
    e.journal.input(e.ticks_run, e.input.states());
    move_followers(e);
    e.voxels.streamer.tick(e.voxels.world, e.jobs); // chunks come and go only here
    begin_entity_tick(e);
    run_spawns(e);
    for (VfPhaseId phase : kPhases) {
        if (phase == VF_PHASE_WORLD_UPDATE) {
            run_fluids(e);
            run_life(e);
        }
        // Includes the sync point: structural changes of the phase become visible to the next one.
        e.systems.run_phase(e, phase, e.tick, e.dt);
    }
    hear_events(e);
    run_particles(e);
    e.tick_times.push(static_cast<float>(static_cast<double>(platform::now_ns() - t0) / 1e6));

    replay_commands(e); // those that came after this tick
    autosave_world(e);

    // Tick boundary: the only place where the game module may be swapped. Never while a command
    // (e.g. sim.step) is running: it may hold references into the registries.
    if (!e.in_command) {
        if (e.args.force_reload_every != 0 && e.tick % e.args.force_reload_every == 0 && e.game.loaded()) {
            std::string error;
            if (!e.game.reload(e, &error)) {
                VF_ERROR("game", "forced reload failed: {}", error);
            }
        } else if (e.args.hot_reload) {
            e.game.poll_hot_reload(e);
        }
    }

    if (e.args.max_ticks != 0 && e.ticks_run >= e.args.max_ticks && !e.quit) {
        VF_INFO("engine", "reached --max-ticks {}", e.args.max_ticks);
        e.quit = true;
    }
}

int engine_run() {
    platform::install_interrupt_handler();

    LaunchArgs args;
    std::string error;
    std::vector<std::string> argv = platform::command_line_args();
    Packaged packaged;
    if (!read_start_file(platform::program_dir(), &argv, &packaged, &error)) {
        std::fprintf(stderr, "error: %s\n", error.c_str());
        platform::message_box("VoxForge", error);
        return 2;
    }
    if (packaged.on) {
        args.log_dir = packaged.log_dir; // --log-dir still wins
    }
    if (!parse_args(argv, &args, &error)) {
        std::fprintf(stderr, "error: %s\n%s", error.c_str(), usage());
        return 2;
    }
    if (args.help) {
        std::fputs(usage(), stdout);
        return 0;
    }

    ReplayRuntime replay;
    if (!args.replay.empty()) {
        if (!read_journal(args.replay, &replay, &error)) {
            std::fprintf(stderr, "error: --replay: %s\n", error.c_str());
            return 2;
        }
        args.seed = replay.header.seed;
        args.tick_rate = replay.header.tick_rate;
        args.game_path = args.game_path.empty() ? replay.header.game : args.game_path;
        args.content = args.content.empty() ? replay.header.content : args.content;
        args.world.clear(); // the journal has what they did
        args.start.clear();
    }

    log::Config log_config;
    log_config.dir = args.log_dir;
    log_config.console_to_stderr = args.rpc == LaunchArgs::RpcMode::Stdio; // stdout carries RPC
    if (!log::init(log_config)) {
        std::fprintf(stderr, "warning: cannot open log file in '%s', logging to console only\n",
                     args.log_dir.c_str());
    }
    VF_PROFILE_THREAD_NAME("main");

    auto engine = std::make_unique<VfEngine>();
    VfEngine& e = *engine;
    e.args = args;
    e.replay = std::move(replay);
    e.dt = 1.0f / static_cast<float>(args.tick_rate);
    e.world_seed = args.seed;
    e.paused = args.paused;
    e.start_ns = platform::now_ns();

#if defined(VF_DEV)
    constexpr const char* kBuild = "dev";
#else
    constexpr const char* kBuild = "release";
#endif
    VF_INFO("engine", "VoxForge engine starting: ABI {}.{}, {} build, {} TPS, {}{}", VF_ABI_MAJOR,
            VF_ABI_MINOR, kBuild, args.tick_rate, args.headless ? "headless" : "windowed",
            args.paused ? ", paused" : "");

    std::string about = std::format("engine: ABI {}.{}, {} build, compiled {}\narguments:", VF_ABI_MAJOR,
                                    VF_ABI_MINOR, kBuild, __DATE__);
    for (const std::string& a : argv) {
        about += " " + a;
    }
    platform::crash_about(about);
    if (const std::string last = platform::crash_watch(args.log_dir); !last.empty()) {
        VF_WARN("engine", "the last run crashed, report: {}", last);
        // Nothing is ever sent by itself: the player decides (ADR-103).
        if (packaged.on && !args.headless &&
            platform::ask_box(
                packaged.title,
                ui::Translator().tr("The game broke down last time. Show the report, so that you can "
                                    "send it to the author? It is never sent by itself."))) {
            platform::show_in_folder(last);
        }
    }

    register_engine_resources(e);
    register_entity_types(e);
    e.command_buffer.reset(&e.world, 0, true);
    e.jobs.start(args.threads != 0 ? args.threads : jobs::Pool::default_thread_count());
    update_time_resource(e);
    register_builtin_commands(e);
    // A replay must not overwrite what it plays.
    if (!e.journal.open(args.log_dir, e.replay.on() ? "replay.jsonl" : "commands.jsonl")) {
        VF_WARN("engine", "cannot open {}/commands.jsonl: commands are not journaled", args.log_dir);
    }
    JournalHeader header{args.seed, args.tick_rate, {}, {}};
    header.game = args.game_path.empty() ? std::string() : platform::path_absolute(args.game_path);
    for (const std::string& pack : args.content) {
        header.content.push_back(platform::path_absolute(pack));
    }
    e.journal.begin(header);

    int exit_code = 0;
    if (!load_voxel_content(e, args.content) || !load_block_content(e, args.content)) {
        VF_ERROR("engine", "content packs have errors (see above)");
        exit_code = 2;
    }
    if (exit_code == 0 && !args.headless) {
        e.window =
            platform::window_create(packaged.on ? packaged.title.c_str() : "VoxForge", 1280, 720, &error);
        if (!e.window) {
            VF_ERROR("engine", "cannot create window: {}", error);
            exit_code = 2;
        }
        if (e.window) {
            e.renderer = new render::Renderer();
            e.renderer->prefer_gpu(args.gpu);
            if (!e.renderer->init_window(e.window, &e.jobs, kGpuValidation, &error)) {
                VF_ERROR("render", "{}. The windowed engine needs Vulkan 1.3; use --headless without a GPU",
                         error);
                exit_code = 2;
            } else {
                const render::GpuInfo& gpu = e.renderer->info();
                platform::crash_about(
                    std::format("{}\ngraphics card: {}, {}", about, gpu.device_name, gpu.driver));
                if (args.launcher.empty()) {
                    open_graphics(e);
                }
            }
        }
    }
    if (exit_code == 0) {
        if (args.game_path.empty()) {
            VF_WARN("engine", "no --game given: running the engine without a game");
        } else if (!e.game.load(e, args.game_path, &error)) {
            VF_ERROR("engine", "{}", error);
            exit_code = 2;
        }
    }
    if (exit_code == 0 &&
        (!load_sounds(e, &error) || !load_weather(e, &error) || !load_particles(e, &error) ||
         !load_creatures(e, &error))) { // before the tables that name them
        VF_ERROR("content", "{}", error);
        exit_code = 2;
    }
    if (exit_code == 0 && (!load_content_resources(e, &error) || !load_content_tables(e, &error))) {
        VF_ERROR("content", "{}", error);
        exit_code = 2;
    }
    if (exit_code == 0 && !args.editor && !load_game_ui(e, &error)) {
        VF_ERROR("ui", "{}", error);
        exit_code = 2;
    }
    load_player_keys(e);
    if (exit_code == 0) {
        load_player_resources(e);
    }
    // RPC starts after the game is loaded, so the first cmd.list already sees game commands.
    if (exit_code == 0 && !start_rpc(e, &error)) {
        VF_ERROR("rpc", "cannot start RPC server: {}", error);
        exit_code = 2;
    }
    if (exit_code == 0 && e.args.editor && !start_editor(e, &error)) {
        VF_ERROR("editor", "{}", error);
        exit_code = 2;
    }
    if (exit_code == 0 && !args.launcher.empty() && !start_launcher(e, &error)) {
        VF_ERROR("launcher", "{}", error);
        exit_code = 2;
    }
    // Without the editor the window shows the game: its world.
    if (e.window && !e.args.editor && args.launcher.empty()) {
        viewport_show_world(e, true);
    }
    if (exit_code == 0 && !args.world.empty() && !open_world(e, &error)) {
        VF_ERROR("engine", "--world: {}", error);
        exit_code = 2;
    }
    if (exit_code == 0 && !args.start.empty() && !start_command(e, &error)) {
        VF_ERROR("engine", "--start: {}", error);
        exit_code = 2;
    }
    if (exit_code == 0 && e.window && args.launcher.empty() && !args.no_sound) {
        open_sound(e);
    }
    if (exit_code == 0 && e.replay.on()) {
        for (const std::string& note : e.replay.notes) {
            VF_WARN("replay", "{}", note);
        }
        replay_commands(e); // before the first tick
    }
    e.packs.watch = !e.replay.on() && args.launcher.empty() && !args.content.empty() &&
                    (args.watch_content || (e.window && args.hot_reload));
    if (exit_code == 0) {
        exit_code = run_loop(e);
    }

    stop_rpc(e);
    close_sound(e);
    e.voxels.streamer.restart(e.jobs); // no chunk job outlives the engine
    poll_world_save(e, true);          // a background save is finished, never cut off
    if (exit_code == 0) {
        save_world_on_exit(e);
    }
    e.game.unload(e);
    e.journal.close(e.ticks_run);
    if (e.editor) {
        e.editor->shutdown(); // before the renderer: ImGui holds Vulkan objects
        delete e.editor;
        e.editor = nullptr;
    }
    if (e.launcher_window) {
        e.launcher_window->shutdown();
        delete e.launcher_window;
        e.launcher_window = nullptr;
    }
    unload_game_ui(e);
    close_graphics(e);
    delete e.renderer; // before the window: the swapchain and surface belong to it
    e.renderer = nullptr;
    if (e.window) {
        platform::window_destroy(e.window);
        e.window = nullptr;
    }
    VF_INFO("engine", "shutdown complete after {} ticks (exit code {})", e.tick, exit_code);
    log::shutdown();
    if (packaged.on && exit_code != 0 && !args.headless) { // a player sees no console
        platform::message_box(
            packaged.title,
            std::format("The game could not run. What happened is written in\n{}\\latest.jsonl",
                        platform::path_absolute(args.log_dir)));
    }
    return exit_code;
}

} // namespace vf
