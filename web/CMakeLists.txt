# The web interface (web/, see its build.mjs): built by npm into this build directory, and installed
# with the dash in the same package:
#   /usr/lib/raydash/web/server.js                 the server, every npm dependency bundled in
#   /usr/share/raydash/web/                        the page
#   /usr/lib/systemd/system/raydash-web.service    port 80, enabled on install like dash.service
#
# RAYDASH_WEB: ON needs npm (the package scripts and CI set it, so a package is never missing the
# web side by accident); AUTO, the default, builds it when npm is found; OFF leaves it out. npm is
# needed to build only: the Pi needs just nodejs, a dependency of the package.
set(RAYDASH_WEB AUTO CACHE STRING "Build and package the web interface: ON, OFF or AUTO (when npm is found)")
set_property(CACHE RAYDASH_WEB PROPERTY STRINGS ON OFF AUTO)

find_program(NPM npm)

if(RAYDASH_WEB STREQUAL "OFF")
    return()
elseif(NOT NPM)
    if(RAYDASH_WEB STREQUAL "ON")
        message(FATAL_ERROR "RAYDASH_WEB is ON, but npm isn't installed (Debian: apt install nodejs npm)")
    endif()
    message(STATUS "npm not found: building without the web interface")
    return()
endif()

set(web_out "${CMAKE_CURRENT_BINARY_DIR}")
set(web_ci_stamp "${web_out}/npm-ci.stamp")

# node_modules in the source tree, as npm wants it, reinstalled when the lockfile changes
add_custom_command(
    OUTPUT "${web_ci_stamp}"
    COMMAND "${NPM}" ci --no-audit --no-fund
    COMMAND "${CMAKE_COMMAND}" -E touch "${web_ci_stamp}"
    DEPENDS package.json package-lock.json
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "npm ci (web)"
    VERBATIM)

file(GLOB_RECURSE web_sources CONFIGURE_DEPENDS
    app/* server/src/* shared/*)

add_custom_command(
    OUTPUT "${web_out}/server.js" "${web_out}/www/index.html"
    COMMAND "${NPM}" run --silent build -- "${web_out}"
    DEPENDS "${web_ci_stamp}" ${web_sources} build.mjs vite.config.ts
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Building the web interface"
    VERBATIM)

# Not in ALL: a C++-only build (tests, CI's build matrix) needn't run npm. The package scripts
# build it alongside raydash.
add_custom_target(raydash-web DEPENDS "${web_out}/server.js" "${web_out}/www/index.html")

install(FILES "${web_out}/server.js" DESTINATION lib/raydash/web COMPONENT dash)
install(DIRECTORY "${web_out}/www/" DESTINATION share/raydash/web COMPONENT dash)
install(FILES "${CMAKE_SOURCE_DIR}/packaging/raydash-web.service" DESTINATION lib/systemd/system COMPONENT dash)

set(RAYDASH_WEB_ENABLED ON PARENT_SCOPE)
