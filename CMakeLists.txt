cmake_minimum_required(VERSION 3.28)
project(VoxForge VERSION 0.1.0 LANGUAGES C CXX)

if(NOT WIN32)
    message(FATAL_ERROR "VoxForge targets Windows only (ADR-011).")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Build configurations (docs/architecture/01-overview.md):
#   Debug          -> "debug"   : no optimization, all checks
#   RelWithDebInfo -> "dev"     : optimized + asserts + Tracy + hot reload (default for development)
#   Release        -> "release" : no checks, no Tracy, no RPC
set(CMAKE_CONFIGURATION_TYPES "Debug;RelWithDebInfo;Release" CACHE STRING "" FORCE)
string(REPLACE "/Ob1" "/Ob2" CMAKE_CXX_FLAGS_RELWITHDEBINFO "${CMAKE_CXX_FLAGS_RELWITHDEBINFO}")
string(REPLACE "/Ob1" "/Ob2" CMAKE_C_FLAGS_RELWITHDEBINFO "${CMAKE_C_FLAGS_RELWITHDEBINFO}")
# Our targets build without exceptions (/EHs-c-, see cmake/CompilerOptions.cmake); remove CMake's
# default /EHsc so the flags do not fight. Third-party C++ targets get /EHsc back explicitly.
string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")

# Multi-config generators append /<Config> automatically: build/vs/bin/RelWithDebInfo/...
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_SOURCE_DIR}/cmake)
include(CompilerOptions)
# Release goes to players: no paths of the developer's computer in it, neither in ours nor in libraries.
if(MSVC)
    add_compile_options("$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/d1trimfile:$<SHELL_PATH:${PROJECT_SOURCE_DIR}>\\>")
endif()
include(Dependencies)
include(Shaders)

add_subdirectory(engine)
add_subdirectory(host)
