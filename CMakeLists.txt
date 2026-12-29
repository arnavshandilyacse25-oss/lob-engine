cmake_minimum_required(VERSION 3.20)

project(lob_engine
    VERSION 0.1.0
    DESCRIPTION "Ultra-Low-Latency Limit Order Book and Market Matching Engine"
    LANGUAGES CXX
)

# Require strict C++20 without compiler extensions
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Export compile_commands.json for clangd / IDE tooling
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Default to Release for single-config generators if not specified
if(NOT CMAKE_CONFIGURATION_TYPES AND NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type (Debug, Release, RelWithDebInfo, MinSizeRel)" FORCE)
endif()

option(LOB_BUILD_TESTS "Build Google Test unit tests" ON)
option(LOB_BUILD_BENCHMARKS "Build Google Benchmark suite" ON)

find_package(Threads REQUIRED)

# Header-only interface target for core LOB interfaces and types
add_library(lob_headers INTERFACE)
target_include_directories(lob_headers INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

# Shared compiler warning and optimization flags
add_library(lob_compiler_flags INTERFACE)
if(MSVC)
    target_compile_options(lob_compiler_flags INTERFACE
        /W4
        $<$<CONFIG:Release>:/O2 /DNDEBUG>
        $<$<CONFIG:Debug>:/Od /Zi>
    )
else()
    target_compile_options(lob_compiler_flags INTERFACE
        -Wall
        -Wextra
        -Wpedantic
        $<$<CONFIG:Release>:-O3 -march=native -DNDEBUG>
        $<$<CONFIG:Debug>:-O0 -g3 -fno-omit-frame-pointer>
    )
endif()

# Core LOB library
add_library(lob_core STATIC
    src/naive_order_book.cpp
    src/optimized_order_book.cpp
)
target_link_libraries(lob_core
    PUBLIC lob_headers Threads::Threads
    PRIVATE lob_compiler_flags
)

# Main executable placeholder
add_executable(lob_engine
    src/main.cpp
)
target_link_libraries(lob_engine PRIVATE
    lob_core
    lob_compiler_flags
)

# External dependencies via system package lookup, falling back to FetchContent archives
# (URL archives avoid requiring git in the environment)
include(FetchContent)

if(LOB_BUILD_TESTS)
    enable_testing()

    find_package(GTest QUIET)
    if(NOT GTest_FOUND)
        set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
        set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
        FetchContent_Declare(
            googletest
            URL https://github.com/google/googletest/archive/refs/tags/v1.15.2.tar.gz
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        )
        FetchContent_MakeAvailable(googletest)
    endif()

    include(GoogleTest)

    add_executable(lob_tests
        tests/test_sanity.cpp
        tests/test_naive_order_book.cpp
        tests/test_optimized_order_book.cpp
        tests/test_differential_fuzz.cpp
        tests/test_spsc_queue.cpp
        tests/test_itch_parser.cpp
    )
    target_link_libraries(lob_tests PRIVATE
        lob_core
        lob_compiler_flags
        GTest::gtest_main
    )
    gtest_discover_tests(lob_tests)
endif()

if(LOB_BUILD_BENCHMARKS)
    find_package(benchmark QUIET)
    if(NOT benchmark_FOUND)
        set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
        set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)
        set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
        set(BENCHMARK_ENABLE_WERROR OFF CACHE BOOL "" FORCE)
        FetchContent_Declare(
            googlebenchmark
            URL https://github.com/google/benchmark/archive/refs/tags/v1.9.1.tar.gz
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        )
        FetchContent_MakeAvailable(googlebenchmark)
    endif()

    add_executable(lob_benchmarks
        benchmarks/bench_lob.cpp
    )
    target_link_libraries(lob_benchmarks PRIVATE
        lob_core
        lob_compiler_flags
        benchmark::benchmark_main
    )

    add_executable(lob_latency
        benchmarks/latency_report.cpp
    )
    target_link_libraries(lob_latency PRIVATE
        lob_core
        lob_compiler_flags
    )
endif()
