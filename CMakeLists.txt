cmake_minimum_required(VERSION 3.25 FATAL_ERROR)
project(raydash)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# LTO for Release builds
include(CheckIPOSupported)
check_ipo_supported(RESULT ipo_supported)
if(ipo_supported AND CMAKE_BUILD_TYPE STREQUAL "Release")
    set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
endif()

add_subdirectory(json)
add_subdirectory(googletest)
add_subdirectory(libsensors-cpp)
add_subdirectory(raylib)

# raylib caps its vertex batch at 2048 quads (8192 vertices) on the GLES2 path -- a quarter
# of the desktop limit, to save memory on "embedded systems". The track map alone emits
# ~11k vertices (1860 spline points, and DrawLineEx becomes a 6-vertex triangle strip), so
# it overflows mid-frame. With RL_DEFAULT_BATCH_BUFFERS = 1 that forced flush splits the
# V3D render job in two, which measured as a second render pass and ~15 points more GPU
# load. 4096 quads keeps a full dash in one pass, for roughly 200 KB more vertex buffer.
target_compile_definitions(raylib PUBLIC RL_DEFAULT_BATCH_BUFFER_ELEMENTS=4096)

add_subdirectory(src)
add_subdirectory(test)

add_library(common INTERFACE)

target_compile_options(common INTERFACE
    -Wall
    -Wextra
    -Wshadow
    -Wpedantic
    -Werror

    -Wnon-virtual-dtor
    -Wno-sign-compare
    -Wzero-as-null-pointer-constant
    -Wold-style-cast
    -Wcast-align
    -Wdouble-promotion
    -Wformat=2
    -Wnull-dereference
    -Woverloaded-virtual
    -Wimplicit-fallthrough

    # GCC-specific warnings
    $<$<CXX_COMPILER_ID:GNU>:-Wduplicated-cond>
    $<$<CXX_COMPILER_ID:GNU>:-Wduplicated-branches>
    $<$<CXX_COMPILER_ID:GNU>:-Wuseless-cast>

    -fno-rtti
)

# Sanitizers for Debug builds
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    target_compile_options(common INTERFACE -fsanitize=address,undefined)
    target_link_options(common INTERFACE -fsanitize=address,undefined)
endif()
