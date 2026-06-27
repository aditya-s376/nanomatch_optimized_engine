add_library(nanomatch_core STATIC
    core/version.cpp
    core/baseline_order_book.cpp
    core/fast_order_book.cpp
    io/mapped_file.cpp
    io/csv_event_parser.cpp
    pipeline/pipeline.cpp
)
target_include_directories(nanomatch_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(nanomatch_core PUBLIC Threads::Threads)
target_compile_definitions(nanomatch_core PUBLIC NM_TEST_DATA_DIR="${PROJECT_SOURCE_DIR}/tests/data")

add_executable(nanomatch main.cpp)
target_link_libraries(nanomatch PRIVATE nanomatch_core)
