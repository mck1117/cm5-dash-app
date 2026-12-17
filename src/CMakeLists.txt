add_library(libraydash STATIC)

target_sources(libraydash
    PRIVATE
        annunciator/annunciator.cpp
        annunciator/channel_annunciator_provider.cpp

        app/config_validate.cpp
        app/dash_state.cpp

        data/builtin_channels.cpp
        data/rollover_accumulator.cpp

        io/can_channel_provider.cpp
        io/csv_channel_provider.cpp
        io/gpsd_channel_provider.cpp
        io/lm_sensors_provider.cpp

        log/logger.cpp
        log/racecapture_uploader.cpp

        net/channel_publisher.cpp
        net/interfaces.cpp
        net/network_channel_provider.cpp
        net/protocol.cpp

        resources/resources.cpp

        sysinfo/system_status.cpp

        ui/colors.cpp
        ui/layout.cpp
        ui/page.cpp
        ui/pager.cpp
        ui/qr.cpp
        ui/secondary_viewport.cpp
        ui/text.cpp
        ui/gauges/annunciator_panel.cpp
        ui/gauges/bargraph.cpp
        ui/gauges/channel_table.cpp
        ui/gauges/digital_gauge.cpp
        ui/gauges/history_graph.cpp
        ui/gauges/shift_lights.cpp
        ui/gauges/status_panel.cpp
        ui/gauges/tape_gauge.cpp
        ui/gauges/track_map.cpp

        laps/lap_timer.cpp
        laps/track.cpp
        laps/track_file.cpp
    )

target_include_directories(libraydash PUBLIC .)

# Generates resources_config.h with the source tree's assets/, the last resource root searched,
# for a build that hasn't been installed (see resources/resources.h and the install rules below).
set(RAYDASH_SOURCE_ASSETS_DIR "${CMAKE_SOURCE_DIR}/assets")
configure_file(resources/resources_config.h.in "${CMAKE_CURRENT_BINARY_DIR}/resources_config.h" @ONLY)
target_include_directories(libraydash PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

# The status page shows the web page's address only when the package has one (web/CMakeLists.txt)
if(RAYDASH_WEB_ENABLED)
    target_compile_definitions(libraydash PRIVATE RAYDASH_WEB_INTERFACE)
endif()

target_link_libraries(libraydash
    PRIVATE
        common
        qrcodegen
    PUBLIC
        raylib
        nlohmann_json::nlohmann_json
        sensors-c++
        gps
    )

add_executable(raydash)
target_sources(raydash PRIVATE main.cpp)
target_link_libraries(raydash PRIVATE common libraydash)

add_executable(rayreplay)
target_sources(rayreplay PRIVATE replay.cpp)
target_link_libraries(rayreplay PRIVATE common libraydash)

# `cmake --install . --component dash` lays out <prefix>/bin/raydash and the resources under
# <prefix>/share/raydash (fonts/, tracks/, configs/: assets/ as is), which resources::searchRoots()
# finds relative to the binary. Only raydash: rayreplay isn't installed. The component keeps the
# submodules' own install rules (raylib headers, json, ...) out of it.
install(TARGETS raydash RUNTIME DESTINATION bin COMPONENT dash)
install(DIRECTORY "${CMAKE_SOURCE_DIR}/assets/" DESTINATION share/raydash COMPONENT dash)
