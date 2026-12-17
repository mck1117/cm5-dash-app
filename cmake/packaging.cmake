# The raydash .deb: `cmake --build <dir> --target package` (deploy.sh, install.sh).
#
# Only the `dash` install component goes in (the submodules' own install rules, raylib headers
# and so on, are left out):
#   /usr/bin/raydash
#   /usr/share/raydash/{configs,fonts,tracks}      assets/, see resources/resources.h
#   /usr/lib/systemd/system/dash.service           enabled on install, (re)started where running
#   /usr/lib/raydash/web, /usr/share/raydash/web,  the web interface (web/CMakeLists.txt), when
#   /usr/lib/systemd/system/raydash-web.service    built: likewise enabled and (re)started
#   /usr/lib/tmpfiles.d/raydash.conf               creates the override directory, /data/raydash
#   /etc/default/raydash                           conffile: which config, and the override dir
#
# The same package is installed into an image during its build (in a chroot, where the
# maintainer scripts enable the service without starting it) or onto a running Pi.

# Installing (and so packaging) doesn't first build every target -- tests, googletest, rayreplay,
# one job at a time -- only to package raydash. Build raydash (and raydash-web) before packaging;
# the scripts do.
set(CMAKE_SKIP_INSTALL_ALL_DEPENDENCY ON)

# Directories the install creates are otherwise made with the builder's umask, which can leave
# them group-writable in the package (and so on the Pi).
set(CMAKE_INSTALL_DEFAULT_DIRECTORY_PERMISSIONS
    OWNER_READ OWNER_WRITE OWNER_EXECUTE GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)

install(FILES "${CMAKE_SOURCE_DIR}/packaging/dash.service"
    DESTINATION lib/systemd/system COMPONENT dash)
install(FILES "${CMAKE_SOURCE_DIR}/packaging/raydash.tmpfiles"
    DESTINATION lib/tmpfiles.d RENAME raydash.conf COMPONENT dash)
# Absolute: /etc, not <prefix>/etc. Only meant for packaging (`cmake --install` with a prefix
# would write the real /etc).
install(FILES "${CMAKE_SOURCE_DIR}/packaging/raydash.default"
    DESTINATION /etc/default RENAME raydash COMPONENT dash)

set(CPACK_GENERATOR DEB)
set(CPACK_PACKAGE_NAME raydash)
set(CPACK_PACKAGING_INSTALL_PREFIX /usr)
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Car dashboard: CAN, GPS and lap timing on a DRM display")
set(CPACK_PACKAGE_CONTACT "Matthew Kennedy")
set(CPACK_COMPONENTS_ALL dash)
set(CPACK_DEB_COMPONENT_INSTALL ON)
set(CPACK_COMPONENTS_GROUPING ALL_COMPONENTS_IN_ONE)
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_DEBIAN_PACKAGE_SECTION misc)
# Stripped, with no -dbgsym package: for symbols, build the same commit locally. RelWithDebInfo's
# debug info is otherwise most of the binary (18 MB of a 19 MB one).
set(CPACK_STRIP_FILES ON)

# Building for the Pi from another machine (cmake/aarch64-rpi.cmake): CPack would otherwise ask
# the host's dpkg.
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
    set(CPACK_DEBIAN_PACKAGE_ARCHITECTURE arm64)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64)$")
    set(CPACK_DEBIAN_PACKAGE_ARCHITECTURE amd64)
endif()

# Listed rather than worked out by dpkg-shlibdeps, which needs the target's dpkg database and
# binutils. These are the binary's DT_NEEDED (`readelf -d`), by Debian trixie package, with the
# minimums its symbol versions need (GLIBC_2.38, GLIBCXX_3.4.32 = GCC 13); the same
# runtime libraries as cm5-dash-os's stage2-dash-hw/00-deps. init-system-helpers is for the
# maintainer scripts.
set(CPACK_DEBIAN_PACKAGE_DEPENDS
    "libc6 (>= 2.38), libstdc++6 (>= 13), libgcc-s1, libatomic1, libdrm2, libgbm1, libegl1, libgles2, libsensors5, libgps30t64, init-system-helpers")
# The web server's runtime: Node 20 is trixie's, which build.mjs targets
if(RAYDASH_WEB_ENABLED)
    string(APPEND CPACK_DEBIAN_PACKAGE_DEPENDS ", nodejs (>= 20)")
endif()

set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA
    "${CMAKE_SOURCE_DIR}/packaging/postinst"
    "${CMAKE_SOURCE_DIR}/packaging/prerm"
    "${CMAKE_SOURCE_DIR}/packaging/postrm"
    "${CMAKE_SOURCE_DIR}/packaging/conffiles")
set(CPACK_DEBIAN_PACKAGE_CONTROL_STRICT_PERMISSION ON)

# The version comes from git when `cpack` runs, not when CMake configured, so a package built
# after new commits (without reconfiguring) is still versioned by them.
set(CPACK_RAYDASH_SOURCE_DIR "${CMAKE_SOURCE_DIR}")
set(CPACK_PROJECT_CONFIG_FILE "${CMAKE_SOURCE_DIR}/cmake/cpack_version.cmake")

include(CPack)
