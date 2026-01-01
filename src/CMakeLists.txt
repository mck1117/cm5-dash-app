add_executable(raydash)

set_property(TARGET raydash PROPERTY COMPILE_WARNING_AS_ERROR ON)

target_sources(raydash
    PRIVATE
        main.cpp

        ui/page.cpp
        ui/gauges/digital_gauge.cpp
    )

target_include_directories(raydash PRIVATE .)

target_link_libraries(raydash raylib)
