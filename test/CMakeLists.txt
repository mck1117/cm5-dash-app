add_executable(raydash_test)

target_sources(raydash_test
    PRIVATE
        annunciator_test.cpp
        can_channel_provider_test.cpp
        channel_table_test.cpp
        channel_test.cpp
        csv_channel_provider_test.cpp
        dash_state_test.cpp
        history_graph_test.cpp
        lap_timer_test.cpp
        layout_test.cpp
        logger_test.cpp
        page_test.cpp
        pager_test.cpp
        rollover_accumulator_test.cpp
        shift_lights_test.cpp
        track_map_test.cpp
    )

target_link_libraries(raydash_test
    PRIVATE
        common
        gtest_main
        libraydash
    )
