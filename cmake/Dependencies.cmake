# Third-party dependencies, pinned by version and SHA-256 (ADR-014).
include(FetchContent)

# ---- SDL3: window, input, platform ---------------------------------------------------------
set(SDL_SHARED OFF CACHE BOOL "" FORCE)
set(SDL_STATIC ON CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SDL_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(SDL3
    URL https://github.com/libsdl-org/SDL/archive/refs/tags/release-3.4.22.tar.gz
    URL_HASH SHA256=57f2e10625fcc9190e3393d1c28dc9162e86c72414c50fff679d3e3c3519c349
    SYSTEM
)

# ---- Tracy: profiler client (enabled in Debug/Dev, compiled out in Release) ----------------
set(TRACY_ENABLE OFF CACHE BOOL "" FORCE)          # we add TRACY_ENABLE per config below
set(TRACY_ON_DEMAND ON CACHE BOOL "" FORCE)        # zero cost until the Tracy GUI connects
set(TRACY_ONLY_LOCALHOST ON CACHE BOOL "" FORCE)
set(TRACY_NO_BROADCAST ON CACHE BOOL "" FORCE)
set(TRACY_NO_CALLSTACK ON CACHE BOOL "" FORCE)     # keeps symbol files unlocked for hot reload
set(TRACY_STATIC ON CACHE BOOL "" FORCE)
FetchContent_Declare(tracy
    URL https://github.com/wolfpld/tracy/archive/refs/tags/v0.15.0.tar.gz
    URL_HASH SHA256=3d57da54aa67d7875da1e8fecd0bd5957675cef73c27dd52bffb6ab8d290a5e6
    SYSTEM
)

FetchContent_MakeAvailable(SDL3 tracy)
target_compile_definitions(TracyClient PUBLIC $<$<NOT:$<CONFIG:Release>>:TRACY_ENABLE>)
target_compile_options(TracyClient PRIVATE /EHsc)

# ---- yyjson: JSON reader/writer for RPC and reflection ---------------------------------------
set(YYJSON_INSTALL OFF CACHE BOOL "" FORCE)
set(YYJSON_BUILD_TESTS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(yyjson
    URL https://github.com/ibireme/yyjson/archive/refs/tags/0.13.0.tar.gz
    URL_HASH SHA256=34e0f62a2bc11ab20d601e8ca1cc2b2079503aa45119a19133d89d19b94a0fae
    SYSTEM
)
FetchContent_MakeAvailable(yyjson)

# ---- flecs: ECS storage and queries (ADR-003, ADR-021) ---------------------------------------
# Only the amalgamated distr/flecs.c is compiled, into our own static target: no addons (custom
# build), no flecs pipeline or threads — the engine has its own scheduler. SOURCE_SUBDIR points at
# a directory without CMakeLists.txt, so MakeAvailable only downloads the sources.
FetchContent_Declare(flecs
    URL https://github.com/SanderMertens/flecs/archive/refs/tags/v4.1.6.tar.gz
    URL_HASH SHA256=29ccf56961b7ffbd38cce2227a06c0722c7df464422e86619a65ee37bb31bae7
    SOURCE_SUBDIR distr
    SYSTEM
)
FetchContent_MakeAvailable(flecs)
add_library(vf_flecs STATIC ${flecs_SOURCE_DIR}/distr/flecs.c)
target_include_directories(vf_flecs SYSTEM PUBLIC ${flecs_SOURCE_DIR}/distr)
target_compile_definitions(vf_flecs
    PUBLIC  FLECS_CUSTOM_BUILD FLECS_OS_API_IMPL $<$<CONFIG:Debug>:FLECS_LOG> # Debug: assert messages
    PRIVATE $<$<CONFIG:Debug>:FLECS_DEBUG>
)
if(MSVC)
    target_compile_options(vf_flecs PRIVATE /W0 /utf-8 /fp:precise)
endif()

# ---- zstd: compression of model files and undo deltas (ADR-026) ---------------------------------
set(ZSTD_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_SHARED OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(ZSTD_LEGACY_SUPPORT OFF CACHE BOOL "" FORCE)
set(ZSTD_MULTITHREAD_SUPPORT OFF CACHE BOOL "" FORCE) # threads only from the engine pool (golden rule 10)
FetchContent_Declare(zstd
    URL https://github.com/facebook/zstd/releases/download/v1.5.7/zstd-1.5.7.tar.gz
    URL_HASH SHA256=eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3
    SOURCE_SUBDIR build/cmake
    SYSTEM
)
FetchContent_MakeAvailable(zstd)
add_library(vf_zstd INTERFACE)
target_link_libraries(vf_zstd INTERFACE libzstd_static)
target_include_directories(vf_zstd SYSTEM INTERFACE ${zstd_SOURCE_DIR}/lib)

# ---- toml++: model files and recipes (owner decision 2026-12-04, ADR-031) -----------------------
# Header-only, without exceptions (the engine builds with /EHs-c-). Included by one .cpp only.
FetchContent_Declare(tomlplusplus
    URL https://github.com/marzer/tomlplusplus/archive/refs/tags/v3.4.0.tar.gz
    URL_HASH SHA256=8517f65938a4faae9ccf8ebb36631a38c1cadfb5efa85d9a72e15b9e97d25155
    SOURCE_SUBDIR do-not-build # header-only: skip its CMakeLists
    SYSTEM
)
FetchContent_MakeAvailable(tomlplusplus)
add_library(vf_tomlpp INTERFACE)
target_include_directories(vf_tomlpp SYSTEM INTERFACE ${tomlplusplus_SOURCE_DIR}/include)
target_compile_definitions(vf_tomlpp INTERFACE TOML_EXCEPTIONS=0 TOML_ENABLE_FORMATTERS=0)
