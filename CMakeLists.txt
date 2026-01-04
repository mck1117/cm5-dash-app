cmake_minimum_required(VERSION 3.25 FATAL_ERROR)
project(raydash)

set (CMAKE_CXX_STANDARD 20)

add_subdirectory(raylib)
add_subdirectory(json)
add_subdirectory(libsensors-cpp)

add_subdirectory(src)
