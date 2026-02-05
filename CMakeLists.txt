cmake_minimum_required(VERSION 3.25 FATAL_ERROR)
project(raydash)

set (CMAKE_CXX_STANDARD 20)
set (CMAKE_CXX_STANDARD_REQUIRED ON)

add_subdirectory(json)
add_subdirectory(googletest)
add_subdirectory(libsensors-cpp)
add_subdirectory(raylib)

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

    -fno-rtti
)
