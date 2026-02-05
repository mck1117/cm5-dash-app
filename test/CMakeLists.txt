add_executable(raydash_test)

target_sources(raydash_test
    PRIVATE
        channel_test.cpp
        logger_test.cpp
    )

target_link_libraries(raydash_test
    PRIVATE
        common
        gtest_main
        libraydash
    )
