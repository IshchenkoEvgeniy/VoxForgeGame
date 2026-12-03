add_library(vfengine SHARED
    src/core/assert.cpp
    src/core/json.cpp
    src/core/log.cpp
    src/core/memory.cpp
    src/core/strings.cpp
    src/platform/net_win32.cpp
    src/platform/platform_win32.cpp
    src/platform/window_sdl.cpp
    src/reflect/reflect.cpp
    src/app/args.cpp
    src/app/engine.cpp
    src/app/game_module.cpp
    src/app/resources.cpp
    src/app/systems.cpp
    src/command/builtin.cpp
    src/command/commands.cpp
    src/rpc/server.cpp
    src/api/engine_api.cpp
    src/api/entry.cpp
)
target_include_directories(vfengine
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_compile_definitions(vfengine PRIVATE VF_ENGINE_BUILD WIN32_LEAN_AND_MEAN NOMINMAX)
target_link_libraries(vfengine PRIVATE SDL3::SDL3-static Tracy::TracyClient yyjson)
vf_set_compile_options(vfengine)

# Prints sizeof/alignof/offsetof of every vf_api.h struct; `cargo xtask check-api` compares it
# with the Rust bindings in rust/vf-sys.
add_executable(vf_api_layout_dump tests/api_layout_dump.c)
target_include_directories(vf_api_layout_dump PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
if(MSVC)
    target_compile_options(vf_api_layout_dump PRIVATE /W4 /WX /utf-8)
endif()
