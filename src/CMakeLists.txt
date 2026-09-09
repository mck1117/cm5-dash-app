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

        ui/colors.cpp
        ui/layout.cpp
        ui/page.cpp
        ui/pager.cpp
        ui/secondary_viewport.cpp
        ui/text.cpp
        ui/gauges/annunciator_panel.cpp
        ui/gauges/bargraph.cpp
        ui/gauges/channel_table.cpp
        ui/gauges/digital_gauge.cpp
        ui/gauges/history_graph.cpp
        ui/gauges/shift_lights.cpp
        ui/gauges/tape_gauge.cpp
        ui/gauges/track_map.cpp

        laps/lap_timer.cpp
        laps/track.cpp
        laps/track_file.cpp
    )

target_include_directories(libraydash PUBLIC .)

# Generates text_config.h with an absolute path to the bundled font, so it loads correctly
# regardless of whether raydash/rayreplay are run from build/ or build/src/.
set(RAYDASH_FONT_PATH "${CMAKE_SOURCE_DIR}/assets/B612-Regular.ttf")
configure_file(ui/text_config.h.in "${CMAKE_CURRENT_BINARY_DIR}/text_config.h" @ONLY)
target_include_directories(libraydash PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

target_link_libraries(libraydash
    PRIVATE
        common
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
