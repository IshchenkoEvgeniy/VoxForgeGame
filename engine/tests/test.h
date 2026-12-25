#pragma once

// Minimal native test runner (no third-party framework): `cargo xtask test` runs vf_engine_tests.
// Usage: void my_tests(vf::test::Runner& t) { VF_CHECK(t, 1 + 1 == 2); }

namespace vf::test {

struct Runner {
    const char* current = "";
    int checks = 0;
    int failures = 0;

    void begin(const char* name);
    void check(bool ok, const char* expr, const char* file, int line);
};

} // namespace vf::test

#define VF_CHECK(runner, cond) (runner).check(static_cast<bool>(cond), #cond, __FILE__, __LINE__)

// Test groups, defined in *_tests.cpp and run by engine_tests.cpp.
void run_ecs_tests(vf::test::Runner& t);
void run_systems_tests(vf::test::Runner& t);
void run_jobs_tests(vf::test::Runner& t);
void run_events_tests(vf::test::Runner& t);
void run_voxel_tests(vf::test::Runner& t);
void run_model_tests(vf::test::Runner& t);
void run_file_tests(vf::test::Runner& t);
void run_mesh_tests(vf::test::Runner& t);
void run_raycast_tests(vf::test::Runner& t);
void run_ui_tests(vf::test::Runner& t);
void run_world_tests(vf::test::Runner& t);
void run_world_edit_tests(vf::test::Runner& t);
void run_world_save_tests(vf::test::Runner& t);
void run_worldgen_tests(vf::test::Runner& t);
void run_modifier_tests(vf::test::Runner& t);
void run_generate_tests(vf::test::Runner& t);
void run_mesh_file_tests(vf::test::Runner& t);
void run_rig_tests(vf::test::Runner& t);
void run_render_tests(vf::test::Runner& t);
void run_blocks_tests(vf::test::Runner& t);
void run_box_tests(vf::test::Runner& t);
void run_plan_tests(vf::test::Runner& t);
void run_wiki_tests(vf::test::Runner& t);
void run_board_tests(vf::test::Runner& t);
void run_stages_tests(vf::test::Runner& t);
void run_launcher_tests(vf::test::Runner& t);
void run_entity_tests(vf::test::Runner& t);
void run_nav_tests(vf::test::Runner& t);
void run_day_tests(vf::test::Runner& t);
void run_weather_tests(vf::test::Runner& t);
void run_reliability_tests(vf::test::Runner& t);
void run_life_tests(vf::test::Runner& t);
void run_creature_tests(vf::test::Runner& t);
void run_content_tests(vf::test::Runner& t);
void run_fluid_tests(vf::test::Runner& t);
void run_particle_tests(vf::test::Runner& t);
void run_audio_tests(vf::test::Runner& t);
void run_physics_tests(vf::test::Runner& t);
void run_game_ui_tests(vf::test::Runner& t);
void run_world_view_tests(vf::test::Runner& t);
