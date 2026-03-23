add_executable(raydash_test)

target_sources(raydash_test
    PRIVATE
        channel_test.cpp
        csv_channel_provider_test.cpp
        logger_test.cpp
        pager_test.cpp
    )

target_link_libraries(raydash_test
    PRIVATE
        common
        gtest_main
        libraydash
    )
