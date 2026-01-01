add_executable(raydash)

set_property(TARGET raydash PROPERTY COMPILE_WARNING_AS_ERROR ON)

target_sources(raydash
    PRIVATE
        main.cpp

        io/can_channel_provider.cpp
        io/can_reader.cpp

        ui/page.cpp
        ui/gauges/digital_gauge.cpp
    )

target_include_directories(raydash PRIVATE .)

target_link_libraries(raydash PRIVATE raylib nlohmann_json::nlohmann_json)
