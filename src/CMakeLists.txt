add_executable(raydash)

set_property(TARGET raydash PROPERTY COMPILE_WARNING_AS_ERROR ON)

target_sources(raydash
    PRIVATE
        main.cpp

        data/builtin_channels.cpp

        io/can_channel_provider.cpp
        io/csv_channel_provider.cpp
        io/lm_sensors_provider.cpp

        log/logger.cpp

        ui/page.cpp
        ui/pager.cpp
        ui/gauges/bargraph.cpp
        ui/gauges/digital_gauge.cpp

        laps/lap_timer.cpp
        laps/track.cpp
    )

target_include_directories(raydash PRIVATE .)

target_link_libraries(raydash
    PRIVATE
        common
        raylib
        nlohmann_json::nlohmann_json
        sensors-c++
    )
