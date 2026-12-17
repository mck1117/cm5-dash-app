cmake_minimum_required(VERSION 3.25 FATAL_ERROR)
project(raydash)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# LTO and unused-section removal for the optimised builds, Release and RelWithDebInfo (what the
# .deb is built as). Set before the subdirectories so raylib and the rest get them too. Measured
# on the arm64 package (stripped): 1.42 MB with neither, 0.95 MB with gc-sections, 0.83 MB with
# LTO, 0.82 MB with both. Debug keeps neither, for build speed and debuggability.
include(CheckIPOSupported)
check_ipo_supported(RESULT ipo_supported)
if(CMAKE_BUILD_TYPE MATCHES "^(Release|RelWithDebInfo)$")
    if(ipo_supported)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)
    endif()
    add_compile_options(-ffunction-sections -fdata-sections)
    add_link_options(-Wl,--gc-sections)
endif()

add_subdirectory(json)
add_subdirectory(googletest)
# libsensors-cpp is built here rather than with its own CMakeLists.txt, which only makes a shared
# library (one more file to install and find at runtime) and asks for CMake 3.1, which CMake 4
# refuses. Same target name, so nothing linking it changes. Static: it's linked into raydash.
add_library(sensors-c++ STATIC
    libsensors-cpp/src/sensors.cpp
    libsensors-cpp/src/error.cpp)
target_include_directories(sensors-c++ PUBLIC libsensors-cpp/include)
find_library(LIBSENSORS sensors REQUIRED)
target_link_libraries(sensors-c++ PUBLIC ${LIBSENSORS})
add_subdirectory(raylib)

# raylib caps its vertex batch at 2048 quads (8192 vertices) on the GLES2 path -- a quarter
# of the desktop limit, to save memory on "embedded systems". The track map alone emits
# ~11k vertices (1860 spline points, and DrawLineEx becomes a 6-vertex triangle strip), so
# it overflows mid-frame. With RL_DEFAULT_BATCH_BUFFERS = 1 that forced flush splits the
# V3D render job in two, which measured as a second render pass and ~15 points more GPU
# load. 4096 quads keeps a full dash in one pass, for roughly 200 KB more vertex buffer.
target_compile_definitions(raylib PUBLIC RL_DEFAULT_BATCH_BUFFER_ELEMENTS=4096)

add_subdirectory(third_party/qrcodegen)
# Before src: it sets RAYDASH_WEB_ENABLED, which src and the packaging read
add_subdirectory(web)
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
include(cmake/packaging.cmake)
