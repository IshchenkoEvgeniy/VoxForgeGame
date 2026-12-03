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
