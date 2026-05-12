cmake_minimum_required(VERSION 3.21)
project(nanomatch VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)   # helps Copilot / clangd / IntelliSense

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

option(NANOMATCH_BUILD_TESTS      "Build unit tests"  ON)
option(NANOMATCH_BUILD_BENCHMARKS "Build benchmarks"  ON)
set(NANOMATCH_SANITIZER "" CACHE STRING "Sanitizer: '', address, thread")

# Release: -O3 + native ISA. Debug: symbols, no opt.
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -march=native -DNDEBUG")
set(CMAKE_CXX_FLAGS_DEBUG   "-g -O0")
add_compile_options(-Wall -Wextra -Wpedantic)

if(NANOMATCH_SANITIZER STREQUAL "address")
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
elseif(NANOMATCH_SANITIZER STREQUAL "thread")
  add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
  add_link_options(-fsanitize=thread)
endif()

find_package(Threads REQUIRED)

# ---- Third-party (downloaded once at configure time) ----
# Offline fallback: clone the repos into third_party/ and configure with
#   -DFETCHCONTENT_SOURCE_DIR_GOOGLETEST=$PWD/third_party/googletest
#   -DFETCHCONTENT_SOURCE_DIR_BENCHMARK=$PWD/third_party/benchmark
include(FetchContent)
if(NANOMATCH_BUILD_TESTS)
  FetchContent_Declare(googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG        v1.15.2
    GIT_SHALLOW    TRUE)
  set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
  set(BUILD_GMOCK   OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(googletest)
endif()
if(NANOMATCH_BUILD_BENCHMARKS)
  FetchContent_Declare(benchmark
    GIT_REPOSITORY https://github.com/google/benchmark.git
    GIT_TAG        v1.8.3
    GIT_SHALLOW    TRUE)
  set(BENCHMARK_ENABLE_TESTING      OFF CACHE BOOL "" FORCE)
  set(BENCHMARK_ENABLE_GTEST_TESTS  OFF CACHE BOOL "" FORCE)
  set(BENCHMARK_ENABLE_INSTALL      OFF CACHE BOOL "" FORCE)
  set(BENCHMARK_ENABLE_WERROR       OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(benchmark)
endif()

add_subdirectory(src)
if(NANOMATCH_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
if(NANOMATCH_BUILD_BENCHMARKS)
  add_subdirectory(benchmarks)
endif()
