add_executable(nanomatch_tests
    test_smoke.cpp
    test_conformance.cpp
    test_arena.cpp
)
target_link_libraries(nanomatch_tests PRIVATE nanomatch_core GTest::gtest_main)
include(GoogleTest)
gtest_discover_tests(nanomatch_tests DISCOVERY_TIMEOUT 60)
