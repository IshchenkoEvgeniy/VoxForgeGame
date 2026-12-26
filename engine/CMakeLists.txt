# Engine code is built once as a static library: vfengine.dll is a thin wrapper that exports
# vf_engine_run, and the native tests and benchmarks link the same objects.
add_library(vfengine_lib STATIC
    src/core/assert.cpp
    src/core/compress.cpp
    src/core/json.cpp
    src/core/log.cpp
    src/core/memory.cpp
    src/core/strings.cpp
    src/platform/net_win32.cpp
    src/platform/platform_win32.cpp
    src/platform/process_win32.cpp
    src/platform/crash_win32.cpp
    src/platform/window_sdl.cpp
    src/platform/audio_sdl.cpp
    src/platform/audio_ogg.cpp
    src/audio/mixer.cpp
    src/reflect/reflect.cpp
    src/ecs/world.cpp
    src/ecs/command_buffer.cpp
    src/jobs/pool.cpp
    src/voxel/brick.cpp
    src/voxel/volume.cpp
    src/voxel/brick_io.cpp
    src/voxel/raycast.cpp
    src/world/voxel_registry.cpp
    src/world/voxel_content.cpp
    src/world/channel.cpp
    src/world/voxel_world.cpp
    src/world/edits.cpp
    src/world/light.cpp
    src/world/region_file.cpp
    src/world/blueprint.cpp
    src/world/world_save.cpp
    src/core/noise.cpp
    src/worldgen/terrain.cpp
    src/worldgen/sites.cpp
    src/worldgen/streamer.cpp
    src/mesh/mesher.cpp
    src/model/model.cpp
    src/model/ops.cpp
    src/model/modifiers.cpp
    src/model/evaluate.cpp
    src/model/sculpt.cpp
    src/model/image.cpp
    src/model/generate.cpp
    src/model/mesh_export.cpp
    src/model/rig.cpp
    src/model/tri_mesh.cpp
    src/model/voxelize.cpp
    src/model/session.cpp
    src/model/history.cpp
    src/model/selection.cpp
    src/model/file.cpp
    src/model/vox.cpp
    src/model/recipe.cpp
    src/blocks/shape.cpp
    src/blocks/presets.cpp
    src/blocks/family.cpp
    src/blocks/rules.cpp
    src/blocks/world_blocks.cpp
    src/blocks/block_voxels.cpp
    src/blocks/bench.cpp
    src/blocks/box_model.cpp
    src/plan/plan.cpp
    src/wiki/wiki.cpp
    src/wiki/catalog.cpp
    src/board/board.cpp
    src/stages/stages.cpp
    src/launcher/launcher.cpp
    src/blocks/blockbench.cpp
    src/render/gpu.cpp
    src/render/renderer.cpp
    src/render/buffer.cpp
    src/render/camera.cpp
    src/render/model_meshes.cpp
    src/render/world_meshes.cpp
    src/render/far_land.cpp
    src/render/occlusion.cpp
    src/render/entity_meshes.cpp
    src/render/world_textures.cpp
    src/ui/ui.cpp
    src/ui/game_ui.cpp
    src/ui/game_ui_render.cpp
    src/ui/i18n.cpp
    src/app/args.cpp
    src/app/engine.cpp
    src/app/game_module.cpp
    src/app/resources.cpp
    src/app/events.cpp
    src/app/systems.cpp
    src/app/viewport.cpp
    src/app/voxels.cpp
    src/app/world_state.cpp
    src/app/entities.cpp
    src/app/entity_view.cpp
    src/entity/spatial.cpp
    src/world/collision.cpp
    src/world/cells.cpp
    src/world/light_probe.cpp
    src/nav/path.cpp
    src/sim/fluids.cpp
    src/render/fluid_mesh.cpp
    src/render/sky.cpp
    src/command/builtin_fluids.cpp
    src/app/particles.cpp
    src/render/particle_draw.cpp
    src/render/air_draw.cpp
    src/command/builtin_particles.cpp
    src/app/walk.cpp
    src/app/life.cpp
    src/app/creatures.cpp
    src/app/creature_spawns.cpp
    src/command/builtin_content.cpp
    src/command/builtin_creature.cpp
    src/sim/life.cpp
    src/app/replay.cpp
    src/app/safe_graphics.cpp
    src/app/day.cpp
    src/command/builtin_day.cpp
    src/command/builtin_nav.cpp
    src/physics/body.cpp
    src/app/input.cpp
    src/app/player_settings.cpp
    src/app/saves.cpp
    src/app/sounds.cpp
    src/app/packaged.cpp
    src/command/builtin_audio.cpp
    src/command/builtin_saves.cpp
    src/app/content_resources.cpp
    src/app/content_reload.cpp
    src/app/content_tables.cpp
    src/app/game_ui.cpp
    src/command/builtin_ui.cpp
    src/app/physics.cpp
    src/command/builtin_physics.cpp
    src/command/builtin_input.cpp
    src/entity/models.cpp
    src/entity/sleep.cpp
    src/entity/state_file.cpp
    src/app/stand.cpp
    src/app/stand_game.cpp
    src/app/boxes.cpp
    src/app/plan_doc.cpp
    src/app/wiki_doc.cpp
    src/app/board_doc.cpp
    src/app/stages_doc.cpp
    src/app/launcher.cpp
    src/editor/editor.cpp
    src/editor/panels.cpp
    src/editor/modifiers.cpp
    src/editor/object.cpp
    src/editor/pose.cpp
    src/editor/timeline.cpp
    src/editor/tools.cpp
    src/editor/stand.cpp
    src/editor/boxes.cpp
    src/editor/library.cpp
    src/editor/sounds.cpp
    src/editor/plan_page.cpp
    src/editor/board_page.cpp
    src/editor/board_panel.cpp
    src/editor/stages_page.cpp
    src/editor/wiki_page.cpp
    src/editor/wiki_entry.cpp
    src/editor/wiki_pictures.cpp
    src/editor/launcher_window.cpp
    src/editor/sculpt.cpp
    src/editor/actions.cpp
    src/editor/autosave.cpp
    src/editor/keymap.cpp
    src/editor/command_search.cpp
    src/command/builtin.cpp
    src/command/builtin_ecs.cpp
    src/command/builtin_model.cpp
    src/command/builtin_modifier.cpp
    src/command/builtin_generate.cpp
    src/command/builtin_rig.cpp
    src/command/builtin_render.cpp
    src/model/check.cpp
    src/render/gif.cpp
    src/command/builtin_view.cpp
    src/command/builtin_blocks.cpp
    src/command/builtin_box.cpp
    src/command/builtin_plan.cpp
    src/command/builtin_board.cpp
    src/command/builtin_stages.cpp
    src/command/builtin_wiki.cpp
    src/command/builtin_launcher.cpp
    src/command/builtin_world.cpp
    src/command/builtin_blueprint.cpp
    src/command/builtin_weather.cpp
    src/app/weather.cpp
    src/app/weather_view.cpp
    src/command/builtin_entity.cpp
    src/command/commands.cpp
    src/command/params.cpp
    src/rpc/server.cpp
    src/api/engine_api.cpp
)
target_include_directories(vfengine_lib
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
           ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_compile_definitions(vfengine_lib PUBLIC VF_ENGINE_BUILD WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(vfengine_lib PUBLIC SDL3::SDL3-static Tracy::TracyClient yyjson vf_flecs vf_zstd vf_tomlpp vf_vulkan vf_stb vf_cgltf vf_imgui vf_rmlui dbghelp)
vf_add_shaders(vfengine_lib DIR ${CMAKE_CURRENT_SOURCE_DIR}/shaders SOURCES background.slang model.slang world.slang entity.slang grid.slang reference.slang glow.slang blur.slang imgui.slang ui.slang)
vf_embed_binary(vfengine_lib NAME noto_sans FILE ${VF_FONT_NOTO_SANS} NAMESPACE vf::fonts)
# Shape templates of block families (src/blocks/presets.cpp).
set(VF_SHAPE_DIR ${PROJECT_SOURCE_DIR}/assets/editor/presets/shapes)
foreach(shape beam block button column door fence gate ladder layer pane plate slab slab_vertical stairs tile trapdoor wall)
    vf_embed_binary(vfengine_lib NAME shape_${shape} FILE ${VF_SHAPE_DIR}/${shape}.vfshape.toml NAMESPACE vf::blocks::presets)
endforeach()
vf_set_compile_options(vfengine_lib)

add_library(vfengine SHARED src/api/entry.cpp)
target_include_directories(vfengine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(vfengine PRIVATE vfengine_lib)
vf_set_compile_options(vfengine)

# Native unit tests of engine modules (`cargo xtask test` runs them).
add_executable(vf_engine_tests tests/engine_tests.cpp tests/ecs_tests.cpp tests/systems_tests.cpp tests/jobs_tests.cpp
    tests/events_tests.cpp tests/voxel_tests.cpp tests/model_tests.cpp tests/file_tests.cpp tests/mesh_tests.cpp
    tests/ui_tests.cpp tests/world_tests.cpp tests/world_edit_tests.cpp tests/world_view_tests.cpp tests/world_save_tests.cpp
    tests/worldgen_tests.cpp tests/modifier_tests.cpp tests/generate_tests.cpp tests/mesh_file_tests.cpp tests/rig_tests.cpp tests/render_tests.cpp tests/blocks_tests.cpp
    tests/box_tests.cpp tests/plan_tests.cpp tests/wiki_tests.cpp tests/board_tests.cpp tests/stages_tests.cpp tests/launcher_tests.cpp tests/entity_tests.cpp tests/audio_tests.cpp tests/nav_tests.cpp tests/fluid_tests.cpp tests/particle_tests.cpp tests/day_tests.cpp tests/reliability_tests.cpp tests/life_tests.cpp tests/creature_tests.cpp tests/content_tests.cpp tests/weather_tests.cpp
    tests/physics_tests.cpp tests/game_ui_tests.cpp)
target_link_libraries(vf_engine_tests PRIVATE vfengine_lib)
vf_set_compile_options(vf_engine_tests)

# Benchmark stand (`cargo xtask bench`): phase 2 exit criterion and regressions vs bench/baseline.json.
add_executable(vf_bench bench/bench_main.cpp)
target_link_libraries(vf_bench PRIVATE vfengine_lib)
vf_set_compile_options(vf_bench)

# Prints sizeof/alignof/offsetof of every vf_api.h struct; `cargo xtask check-api` compares it
# with the Rust bindings in rust/vf-sys.
add_executable(vf_api_layout_dump tests/api_layout_dump.c)
target_include_directories(vf_api_layout_dump PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
if(MSVC)
    target_compile_options(vf_api_layout_dump PRIVATE /W4 /WX /utf-8)
endif()
