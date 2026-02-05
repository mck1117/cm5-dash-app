add_executable(raydash_test)

target_sources(raydash_test
    PRIVATE
        dummy.cpp
    )

target_link_libraries(raydash_test PRIVATE gtest_main)
