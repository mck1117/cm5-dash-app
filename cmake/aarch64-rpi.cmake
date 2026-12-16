# Cross-compiles for the dash (Raspberry Pi OS trixie, arm64) from an x86 host with clang + lld.
#
# The sysroot is the dev image's root filesystem: the stage3-dash-dev rootfs from a cm5-dash-os build,
# which has every -dev package the build needs (stage3-dash-dev/01-dev-tools). clang
# takes the C++ standard library, glibc and every other library from there, so the binary is
# linked against exactly what the image ships.
#
# Set RPI_SYSROOT, or check cm5-dash-os out next to this repo and build its image once:
#   cmake -B build-aarch64 -DCMAKE_TOOLCHAIN_FILE=cmake/aarch64-rpi.cmake -DPLATFORM=DRM ...
# deploy.sh does all of that.

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

if(DEFINED ENV{RPI_SYSROOT})
    set(RPI_SYSROOT "$ENV{RPI_SYSROOT}")
else()
    get_filename_component(RPI_SYSROOT
        "${CMAKE_CURRENT_LIST_DIR}/../../cm5-dash-os/work/raspios-trixie-arm64/stage3-dash-dev/rootfs" ABSOLUTE)
endif()
if(NOT EXISTS "${RPI_SYSROOT}/usr/lib/aarch64-linux-gnu/libc.so.6")
    message(FATAL_ERROR "No arm64 sysroot at ${RPI_SYSROOT}: set RPI_SYSROOT, or build the cm5-dash-os image")
endif()
set(CMAKE_SYSROOT "${RPI_SYSROOT}")

set(CMAKE_C_COMPILER clang)
set(CMAKE_CXX_COMPILER clang++)
set(CMAKE_C_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_CXX_COMPILER_TARGET aarch64-linux-gnu)
# Normally detected from the linker; set so find_library() searches usr/lib/aarch64-linux-gnu
# whatever the try-compile mode.
set(CMAKE_LIBRARY_ARCHITECTURE aarch64-linux-gnu)

# raylib only adds /usr/include/libdrm when not cross-compiling with a sysroot; "=" makes the
# path sysroot-relative.
set(CMAKE_C_FLAGS_INIT "-isystem =/usr/include/libdrm")
set(CMAKE_CXX_FLAGS_INIT "-isystem =/usr/include/libdrm")

# The package is stripped (CPACK_STRIP_FILES) with this, not the host's binutils strip, which
# needn't understand arm64.
find_program(CMAKE_STRIP NAMES llvm-strip llvm-strip-22 llvm-strip-21 llvm-strip-20 llvm-strip-19 REQUIRED)

set(CMAKE_EXE_LINKER_FLAGS_INIT "-fuse-ld=lld")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "-fuse-ld=lld")

# Programs (compilers, code generators) from the host; libraries and headers from the sysroot.
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)

set(ENV{PKG_CONFIG_SYSROOT_DIR} "${CMAKE_SYSROOT}")
set(ENV{PKG_CONFIG_LIBDIR} "${CMAKE_SYSROOT}/usr/lib/aarch64-linux-gnu/pkgconfig:${CMAKE_SYSROOT}/usr/share/pkgconfig")
