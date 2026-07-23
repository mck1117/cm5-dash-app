add_library(libraydash STATIC)

target_sources(libraydash
    PRIVATE
        annunciator/annunciator.cpp
        annunciator/channel_annunciator_provider.cpp

        data/builtin_channels.cpp

        io/can_channel_provider.cpp
        io/csv_channel_provider.cpp
        io/gpsd_channel_provider.cpp
        io/lm_sensors_provider.cpp

        log/logger.cpp
        log/racecapture_uploader.cpp

        ui/page.cpp
        ui/pager.cpp
        ui/secondary_viewport.cpp
        ui/gauges/annunciator_panel.cpp
        ui/gauges/bargraph.cpp
        ui/gauges/digital_gauge.cpp

        laps/lap_timer.cpp
        laps/track.cpp
    )

target_include_directories(libraydash PUBLIC .)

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
