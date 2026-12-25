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

# ---- Vulkan: headers, loader (volk), memory (VMA), init (vk-bootstrap); ADR-004, ADR-026, ADR-033 ----
# The engine links no Vulkan SDK: volk loads vulkan-1.dll (installed with the GPU driver) at runtime.
FetchContent_Declare(vulkan_headers
    URL https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/vulkan-sdk-1.4.363.0.tar.gz
    URL_HASH SHA256=4a078be12bef21cfebc09d878b77a63cff9d68f899254a0b00d0e37ef73e7f7e
    SOURCE_SUBDIR do-not-build
    SYSTEM
)
FetchContent_Declare(volk
    URL https://github.com/zeux/volk/archive/refs/tags/vulkan-sdk-1.4.363.0.tar.gz
    URL_HASH SHA256=1547d8d74395d4048fb3f4a6313da56db626e89b55db238d0d7e8944c8a645f3
    SOURCE_SUBDIR do-not-build
    SYSTEM
)
FetchContent_Declare(vma
    URL https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/archive/refs/tags/v3.5.0.tar.gz
    URL_HASH SHA256=c5f3db848fca9cb9726b41f256cc3007773321fa92a86d1e0902e66474e8a9e3
    SOURCE_SUBDIR do-not-build
    SYSTEM
)
FetchContent_Declare(vk_bootstrap
    URL https://github.com/charles-lunarg/vk-bootstrap/archive/refs/tags/v1.4.363.tar.gz
    URL_HASH SHA256=11927b43a5c5d64646982b273d6436d2243acaa2da8834f7ba382060431155fe
    SOURCE_SUBDIR do-not-build
    SYSTEM
)
FetchContent_MakeAvailable(vulkan_headers volk vma vk_bootstrap)

# One static library: volk + vk-bootstrap compiled here, VMA's implementation in render/vma.cpp.
add_library(vf_vulkan STATIC ${volk_SOURCE_DIR}/volk.c ${vk_bootstrap_SOURCE_DIR}/src/VkBootstrap.cpp
    ${PROJECT_SOURCE_DIR}/engine/src/render/vma_impl.cpp)
target_include_directories(vf_vulkan SYSTEM PUBLIC
    ${vulkan_headers_SOURCE_DIR}/include ${volk_SOURCE_DIR} ${vma_SOURCE_DIR}/include ${vk_bootstrap_SOURCE_DIR}/src)
target_compile_definitions(vf_vulkan PUBLIC VK_NO_PROTOTYPES
    VMA_STATIC_VULKAN_FUNCTIONS=0 VMA_DYNAMIC_VULKAN_FUNCTIONS=1)
if(MSVC)
    # Same STL settings as the engine (no exceptions): vk-bootstrap passes std::vector across.
    target_compile_options(vf_vulkan PRIVATE /W0 /utf-8 /EHs-c-)
    target_compile_definitions(vf_vulkan PRIVATE _HAS_EXCEPTIONS=0)
endif()

# ---- Slang: shader compiler, a build tool only (owner decision 2026-12-04, ADR-033) -------------
# slangc compiles engine/shaders/*.slang to SPIR-V at build time; the SPIR-V is embedded in the
# engine. Nothing of Slang ships with the engine.
FetchContent_Declare(slang
    URL https://github.com/shader-slang/slang/releases/download/v2026.23.1/slang-2026.23.1-windows-x86_64.zip
    URL_HASH SHA256=88957ecbd51e0c45f6eab1c884138dc8a8f77a7f6b8963c9f01931a12e2eca43
    SOURCE_SUBDIR do-not-build
)
FetchContent_MakeAvailable(slang)
set(VF_SLANGC ${slang_SOURCE_DIR}/bin/slangc.exe CACHE INTERNAL "")

# ---- cgltf: reading glTF 2.0 for voxelization (v1.15, MIT; ADR-026, ADR-048) ----------------------
FetchContent_Declare(cgltf
    URL https://github.com/jkuhlmann/cgltf/archive/refs/tags/v1.15.tar.gz
    URL_HASH SHA256=84e352092e5cd6aab7f66de62ddb66beb5e6f18d412ca9d12950d7a55bfef25a
    SOURCE_SUBDIR do-not-build
    SYSTEM
)
FetchContent_MakeAvailable(cgltf)
add_library(vf_cgltf STATIC ${PROJECT_SOURCE_DIR}/engine/src/model/cgltf_impl.cpp)
target_include_directories(vf_cgltf SYSTEM PUBLIC ${cgltf_SOURCE_DIR})
if(MSVC)
    target_compile_options(vf_cgltf PRIVATE /W0 /utf-8 /EHs-c-)
    target_compile_definitions(vf_cgltf PRIVATE _HAS_EXCEPTIONS=0 _CRT_SECURE_NO_WARNINGS)
endif()

# ---- stb: PNG writing (stb_image_write v1.19), PNG and JPEG reading (stb_image); ADR-026.
# OGG Vorbis reading (stb_vorbis); ADR-092 ----------------------------------------------------------
# Public domain, header-only; no releases upstream, so a commit is pinned.
FetchContent_Declare(stb
    URL https://github.com/nothings/stb/archive/6b5799bae8a1fe3792691ef4b72ae26434c3e799.tar.gz
    URL_HASH SHA256=87e9ecd2d2e0cb8fa35bf5a93ea6ca3999595ea4f0a4738ed1aac0a34cbd4da9
    SOURCE_SUBDIR do-not-build
    SYSTEM
)
FetchContent_MakeAvailable(stb)
add_library(vf_stb STATIC ${PROJECT_SOURCE_DIR}/engine/src/render/stb_impl.cpp
    ${PROJECT_SOURCE_DIR}/engine/src/platform/stb_vorbis_impl.cpp)
target_include_directories(vf_stb SYSTEM PUBLIC ${stb_SOURCE_DIR})
if(MSVC)
    target_compile_options(vf_stb PRIVATE /W0 /utf-8 /EHs-c-)
    target_compile_definitions(vf_stb PRIVATE _HAS_EXCEPTIONS=0 _CRT_SECURE_NO_WARNINGS)
endif()

# ---- Dear ImGui (docking branch): editor interface (phase 3 E2; ADR-026, ADR-034) ---------------
# SDL3 + Vulkan backends; Vulkan functions come from volk (IMGUI_IMPL_VULKAN_USE_VOLK).
FetchContent_Declare(imgui
    URL https://github.com/ocornut/imgui/archive/refs/tags/v1.93.1-docking.tar.gz
    URL_HASH SHA256=055a0b9023905e7ad9c0852706a7b19ca4cc8a34e56f4b25732edb9d8efda961
    SOURCE_SUBDIR do-not-build
    SYSTEM
)
FetchContent_MakeAvailable(imgui)
add_library(vf_imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp
)
target_include_directories(vf_imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_compile_definitions(vf_imgui PUBLIC IMGUI_IMPL_VULKAN_USE_VOLK IMGUI_DISABLE_OBSOLETE_FUNCTIONS)
target_link_libraries(vf_imgui PUBLIC vf_vulkan SDL3::SDL3-static)
if(MSVC)
    target_compile_options(vf_imgui PRIVATE /W0 /utf-8 /EHs-c-)
    target_compile_definitions(vf_imgui PRIVATE _HAS_EXCEPTIONS=0)
endif()

# ---- Noto Sans Regular: interface font with Cyrillic (SIL OFL 1.1; ADR-034) ----------------------
# One file from the Noto project's site repository at a pinned commit (the release zip is 117 MB).
FetchContent_Declare(noto_sans
    URL https://raw.githubusercontent.com/notofonts/notofonts.github.io/28b15b4b43b7bed62b5cf6e6b0b5ff5846270535/fonts/NotoSans/hinted/ttf/NotoSans-Regular.ttf
    URL_HASH SHA256=478c558ea716033cd60c03438f628dfa75694dcf6b5f6d505a2f05fd2b4f3823
    DOWNLOAD_NO_EXTRACT TRUE
)
FetchContent_MakeAvailable(noto_sans)
set(VF_FONT_NOTO_SANS ${noto_sans_SOURCE_DIR}/NotoSans-Regular.ttf CACHE INTERNAL "")

# ---- FreeType: glyphs of the game interface (FreeType License; ADR-064) ---------------------------
# Only what RmlUi needs: no compression libraries, no HarfBuzz.
set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
set(SKIP_INSTALL_ALL ON)
FetchContent_Declare(freetype
    URL https://github.com/freetype/freetype/archive/refs/tags/VER-2-15-0.tar.gz
    URL_HASH SHA256=87c7f1f8699b91e89f773f7dcfa505b044e1dae67f62a55d4e29c3afdcac4fb8
    SYSTEM
    EXCLUDE_FROM_ALL
)

# ---- RmlUi: interface of games, screens in files like HTML and CSS (MIT; ADR-008, ADR-064) --------
FetchContent_Declare(rmlui
    URL https://github.com/mikke89/RmlUi/archive/refs/tags/6.3.tar.gz
    URL_HASH SHA256=d977298bb6147610e5984d5db85ddf284020d655a8713913f6982074f1dbdede
    SOURCE_SUBDIR do-not-build
    SYSTEM
)
FetchContent_MakeAvailable(freetype rmlui)
unset(SKIP_INSTALL_ALL)
file(GLOB_RECURSE vf_rmlui_sources CONFIGURE_DEPENDS ${rmlui_SOURCE_DIR}/Source/Core/*.cpp)
add_library(vf_rmlui STATIC ${vf_rmlui_sources})
target_include_directories(vf_rmlui SYSTEM PUBLIC ${rmlui_SOURCE_DIR}/Include)
target_compile_definitions(vf_rmlui PUBLIC RMLUI_STATIC_LIB PRIVATE RMLUI_FONT_ENGINE_FREETYPE)
target_link_libraries(vf_rmlui PRIVATE freetype)
if(MSVC)
    target_compile_options(vf_rmlui PRIVATE /W0 /utf-8 /EHs-c- /MP)
    target_compile_definitions(vf_rmlui PUBLIC _HAS_EXCEPTIONS=0 PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()
