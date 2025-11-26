add_executable(raydash)

set_property(TARGET raydash PROPERTY COMPILE_WARNING_AS_ERROR ON)

target_sources(raydash
    PRIVATE
        main.cpp
    )

target_link_libraries(raydash raylib)
