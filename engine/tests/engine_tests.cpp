#include "core/log.h"
#include "test.h"

#include <cstdio>
#include <cstring>

namespace vf::test {

void Runner::begin(const char* name) {
    current = name;
    std::printf("  %s\n", name);
}

void Runner::check(bool ok, const char* expr, const char* file, int line) {
    ++checks;
    if (!ok) {
        ++failures;
        std::printf("FAIL [%s] %s:%d: %s\n", current, file, line, expr);
    }
}

} // namespace vf::test

int main(int argc, char** argv) {
    // Unbuffered: an assert (ours or flecs') aborts the process, and its message must not be lost.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    vf::log::Config config;
    config.dir = "target/vf-test-logs/engine-tests";
    config.console = false;
    vf::log::init(config);

    vf::test::Runner t;
    const struct {
        const char* name;
        void (*run)(vf::test::Runner&);
    } groups[] = {
        {"ecs", run_ecs_tests},
        {"jobs", run_jobs_tests},
        {"systems", run_systems_tests},
        {"events", run_events_tests},
        {"voxel", run_voxel_tests},
        {"model", run_model_tests},
        {"file", run_file_tests},
        {"mesh", run_mesh_tests},
        {"ui", run_ui_tests},
        {"raycast", run_raycast_tests},
        {"world", run_world_tests},
        {"world_edit", run_world_edit_tests},
        {"world_view", run_world_view_tests},
        {"world_save", run_world_save_tests},
        {"worldgen", run_worldgen_tests},
        {"modifier", run_modifier_tests},
        {"generate", run_generate_tests},
        {"mesh_file", run_mesh_file_tests},
        {"rig", run_rig_tests},
        {"render", run_render_tests},
        {"blocks", run_blocks_tests},
        {"box", run_box_tests},
        {"plan", run_plan_tests},
        {"wiki", run_wiki_tests},
        {"board", run_board_tests},
        {"stages", run_stages_tests},
        {"launcher", run_launcher_tests},
        {"entity", run_entity_tests},
        {"physics", run_physics_tests},
        {"audio", run_audio_tests},
        {"nav", run_nav_tests},
        {"fluids", run_fluid_tests},
        {"particles", run_particle_tests},
        {"day", run_day_tests},
        {"weather", run_weather_tests},
        {"reliability", run_reliability_tests},
        {"life", run_life_tests},
        {"creatures", run_creature_tests},
        {"content", run_content_tests},
        {"game_ui", run_game_ui_tests},
    };
    for (const auto& g : groups) { // all, or the ones named on the command line
        bool wanted = argc < 2;
        for (int i = 1; i < argc; ++i) {
            wanted = wanted || std::strcmp(argv[i], g.name) == 0;
        }
        if (wanted) {
            g.run(t);
        }
    }

    vf::log::shutdown();
    std::printf("%d checks, %d failures\n", t.checks, t.failures);
    return t.failures == 0 ? 0 : 1;
}
