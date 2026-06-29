add_executable(nanomatch_tests
    test_smoke.cpp
    test_conformance.cpp
    test_arena.cpp
    test_arena_array.cpp
    test_fast_order_book.cpp
    test_fast_book.cpp
    test_differential.cpp
    test_oracle.cpp
    test_io.cpp
    test_spsc.cpp
    test_pipeline.cpp
)
target_link_libraries(nanomatch_tests PRIVATE nanomatch_core GTest::gtest_main)
include(GoogleTest)
gtest_discover_tests(nanomatch_tests DISCOVERY_TIMEOUT 60)
