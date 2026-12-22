#include "core/log.h"
#include "test.h"

#include <cstdio>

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

int main() {
    // Unbuffered: an assert (ours or flecs') aborts the process, and its message must not be lost.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    vf::log::Config config;
    config.dir = "target/vf-test-logs/engine-tests";
    config.console = false;
    vf::log::init(config);

    vf::test::Runner t;
    run_ecs_tests(t);
    run_jobs_tests(t);
    run_systems_tests(t);
    run_events_tests(t);
    run_voxel_tests(t);
    run_model_tests(t);
    run_file_tests(t);
    run_mesh_tests(t);
    run_ui_tests(t);
    run_raycast_tests(t);
    run_world_tests(t);
    run_world_edit_tests(t);
    run_world_view_tests(t);
    run_world_save_tests(t);
    run_worldgen_tests(t);
    run_modifier_tests(t);
    run_generate_tests(t);
    run_mesh_file_tests(t);
    run_rig_tests(t);
    run_render_tests(t);
    run_blocks_tests(t);
    run_box_tests(t);
    run_plan_tests(t);

    vf::log::shutdown();
    std::printf("%d checks, %d failures\n", t.checks, t.failures);
    return t.failures == 0 ? 0 : 1;
}
