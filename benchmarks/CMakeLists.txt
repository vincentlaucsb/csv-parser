cmake_minimum_required(VERSION 3.14)
project(csv_parser_comparison_benchmarks LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(CSV_BENCH_FETCH_GOOGLE_BENCHMARK "Fetch Google Benchmark if it is not installed" ON)
option(CSV_BENCH_FETCH_FAST_CPP_CSV_PARSER "Fetch fast-cpp-csv-parser if no include dir is provided" ON)
option(CSV_BENCH_FETCH_RAPIDCSV "Fetch rapidcsv if no include dir is provided" ON)
option(CSV_BENCH_FETCH_GLAZE "Fetch Glaze if no include dir is provided" ON)
option(CSV_BENCH_RUST_CSV "Include rust-csv collection and checksum benchmarks (requires Cargo)" OFF)
option(CSV_BENCH_ARROW "Include native Apache Arrow CSV comparisons" OFF)
option(CSV_BENCH_ZSV "Include libzsv v1.4.4 in the native-struct and vehicle ID benchmarks" OFF)
option(CSV_BENCH_SMOKE_ONLY "Build only standalone csv-parser benchmarks without comparison dependencies" OFF)
option(CSV_BENCH_INTERNAL_ONLY "Build csv-parser benchmarks without external parser dependencies" OFF)

set(FAST_CPP_CSV_PARSER_INCLUDE_DIR "" CACHE PATH "Path containing fast-cpp-csv-parser csv.h")
set(RAPIDCSV_INCLUDE_DIR "" CACHE PATH "Path containing rapidcsv.h")
set(GLAZE_INCLUDE_DIR "" CACHE PATH "Path containing the glaze include directory")

include(FetchContent)
set(FETCHCONTENT_UPDATES_DISCONNECTED ON CACHE BOOL "Do not update already-populated benchmark dependencies" FORCE)

set(CSV_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(CSV_BUILD_INDEXED_EDITOR ON CACHE BOOL "" FORCE)
get_filename_component(CSV_PARSER_ROOT "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
add_subdirectory("${CSV_PARSER_ROOT}" "${CMAKE_CURRENT_BINARY_DIR}/csv-parser" EXCLUDE_FROM_ALL)

function(csv_bench_add_executable target)
    add_executable(${target} ${ARGN})
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/shared")
endfunction()

csv_bench_add_executable(csv_parser_msvc_smoke internal/read/csv_parser_msvc_smoke.cpp)
target_link_libraries(csv_parser_msvc_smoke PRIVATE csv)

csv_bench_add_executable(csv_parser_indexed_bench internal/indexed_editor/csv_parser_indexed_bench.cpp)
target_link_libraries(csv_parser_indexed_bench PRIVATE csv_indexed)

if(CSV_ENABLE_EXCEPTIONS AND CSV_COMPILER_HAS_EXCEPTIONS)
    csv_bench_add_executable(csv_parser_resume internal/read/resume.cpp)
    target_link_libraries(csv_parser_resume PRIVATE csv)

    csv_bench_add_executable(csv_parser_iterators internal/iterators/iterators.cpp)
    target_link_libraries(csv_parser_iterators PRIVATE csv)

    csv_bench_add_executable(csv_parser_checked_write internal/write/checked_write.cpp)
    target_link_libraries(csv_parser_checked_write PRIVATE csv)

    csv_bench_add_executable(csv_parser_small_files internal/small_files/read.cpp)
    target_link_libraries(csv_parser_small_files PRIVATE csv)

    csv_bench_add_executable(csv_parser_collection_bench internal/native_structs/csv_parser_collection_bench.cpp)
    target_link_libraries(csv_parser_collection_bench PRIVATE csv)

    csv_bench_add_executable(csv_document_bench internal/indexed_editor/csv_document_bench.cpp)
    target_link_libraries(csv_document_bench PRIVATE csv_indexed)
endif()

if(CSV_BENCH_SMOKE_ONLY)
    return()
endif()

find_package(benchmark CONFIG QUIET)
if(NOT benchmark_FOUND)
    if(NOT CSV_BENCH_FETCH_GOOGLE_BENCHMARK)
        message(FATAL_ERROR "Google Benchmark was not found. Install it or enable CSV_BENCH_FETCH_GOOGLE_BENCHMARK.")
    endif()

    set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(
        google_benchmark
        GIT_REPOSITORY https://github.com/google/benchmark.git
        GIT_TAG v1.8.5
    )
    FetchContent_MakeAvailable(google_benchmark)
endif()

csv_bench_add_executable(csv_parser_read_bench internal/read/csv_parser_read_bench.cpp)
target_link_libraries(csv_parser_read_bench PRIVATE csv benchmark::benchmark)

csv_bench_add_executable(csv_parser_multi_pass_bench
    shared/comparison_main.cpp
    comparisons/analysis/analysis.cpp
    comparisons/analysis/readers.cpp
    comparisons/multi_pass/csv_parser_multi_pass_bench.cpp
    comparisons/native_structs/native_structs_bench.cpp
    comparisons/all_columns_checksum/all_columns_checksum_bench.cpp
    internal/checksum/csv_parser_checksum_bench.cpp
)
if(NOT CSV_BENCH_INTERNAL_ONLY)
    target_sources(csv_parser_multi_pass_bench PRIVATE
        comparisons/all_columns_checksum/all_columns_checksum_peers.cpp
    )
endif()
target_sources(csv_parser_multi_pass_bench PRIVATE
    internal/checksum/chunk_parallel_checksum_bench.cpp
    comparisons/vehicle_ids/vehicle_id_peers.cpp
)
target_link_libraries(csv_parser_multi_pass_bench PRIVATE csv benchmark::benchmark)

if(CSV_BENCH_INTERNAL_ONLY)
    return()
endif()

if(CSV_BENCH_ARROW)
    find_path(ARROW_INCLUDE_DIR NAMES arrow/csv/api.h)
    find_library(ARROW_LIBRARY NAMES arrow)
    if(NOT ARROW_INCLUDE_DIR OR NOT ARROW_LIBRARY)
        message(FATAL_ERROR "Set ARROW_INCLUDE_DIR and ARROW_LIBRARY to use Apache Arrow C++")
    endif()
    target_sources(csv_parser_multi_pass_bench PRIVATE shared/arrow_reader.cpp)
    target_compile_definitions(csv_parser_multi_pass_bench PRIVATE CSV_BENCH_HAS_ARROW)
    target_include_directories(csv_parser_multi_pass_bench SYSTEM PRIVATE "${ARROW_INCLUDE_DIR}")
    target_link_libraries(csv_parser_multi_pass_bench PRIVATE "${ARROW_LIBRARY}")
endif()

if(CSV_BENCH_RUST_CSV)
    include(shared/rust-csv/benchmark.cmake)
endif()

if(CSV_BENCH_ZSV)
    find_path(ZSV_INCLUDE_DIR NAMES zsv.h)
    find_library(ZSV_LIBRARY NAMES zsv libzsv)
    if(NOT ZSV_INCLUDE_DIR OR NOT ZSV_LIBRARY)
        message(FATAL_ERROR "Set ZSV_INCLUDE_DIR and ZSV_LIBRARY to a compatible libzsv v1.4.4 build.")
    endif()
    target_include_directories(csv_parser_multi_pass_bench SYSTEM PRIVATE "${ZSV_INCLUDE_DIR}")
    target_link_libraries(csv_parser_multi_pass_bench PRIVATE "${ZSV_LIBRARY}")
    target_compile_definitions(csv_parser_multi_pass_bench PRIVATE CSV_BENCH_HAS_ZSV=1)
endif()

function(csv_bench_enable_cxx23 target)
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.20)
        set_target_properties(${target} PROPERTIES
            CXX_STANDARD 23
            CXX_STANDARD_REQUIRED ON
        )
    elseif(MSVC)
        target_compile_options(${target} PRIVATE /std:c++latest)
    else()
        target_compile_options(${target} PRIVATE -std=c++23)
    endif()
endfunction()

if(NOT FAST_CPP_CSV_PARSER_INCLUDE_DIR)
    set(_FAST_CPP_CSV_PARSER_FETCHED_DIR "${CMAKE_BINARY_DIR}/_deps/fast_cpp_csv_parser-src")
    if(EXISTS "${_FAST_CPP_CSV_PARSER_FETCHED_DIR}/csv.h")
        set(FAST_CPP_CSV_PARSER_INCLUDE_DIR "${_FAST_CPP_CSV_PARSER_FETCHED_DIR}")
    endif()
endif()

if(NOT FAST_CPP_CSV_PARSER_INCLUDE_DIR AND CSV_BENCH_FETCH_FAST_CPP_CSV_PARSER)
    FetchContent_Declare(
        fast_cpp_csv_parser
        GIT_REPOSITORY https://github.com/ben-strasser/fast-cpp-csv-parser.git
        GIT_TAG 574a9fe4d323ba63416877a4a5fe59088d37aa34
    )
    FetchContent_MakeAvailable(fast_cpp_csv_parser)
    set(FAST_CPP_CSV_PARSER_INCLUDE_DIR "${fast_cpp_csv_parser_SOURCE_DIR}")
endif()

if(FAST_CPP_CSV_PARSER_INCLUDE_DIR)
    target_include_directories(csv_parser_multi_pass_bench SYSTEM PRIVATE "${FAST_CPP_CSV_PARSER_INCLUDE_DIR}")
    target_compile_definitions(csv_parser_multi_pass_bench PRIVATE
        CSV_BENCH_HAS_STRASSER=1 CSV_IO_NO_THREAD)

    csv_bench_add_executable(bound_read_bench comparisons/bound_reads/bound_read_bench.cpp)
    target_compile_definitions(bound_read_bench PRIVATE CSV_IO_NO_THREAD)
    target_include_directories(bound_read_bench PRIVATE "${FAST_CPP_CSV_PARSER_INCLUDE_DIR}")
    target_link_libraries(bound_read_bench PRIVATE csv benchmark::benchmark)

    csv_bench_add_executable(fast_cpp_csv_parser_read_bench comparisons/read/fast_cpp_csv_parser_read_bench.cpp)
    target_include_directories(fast_cpp_csv_parser_read_bench PRIVATE "${FAST_CPP_CSV_PARSER_INCLUDE_DIR}")
    target_link_libraries(fast_cpp_csv_parser_read_bench PRIVATE benchmark::benchmark)

    csv_bench_add_executable(fast_cpp_csv_parser_multi_pass_bench comparisons/multi_pass/fast_cpp_csv_parser_multi_pass_bench.cpp)
    target_include_directories(fast_cpp_csv_parser_multi_pass_bench PRIVATE "${FAST_CPP_CSV_PARSER_INCLUDE_DIR}")
    target_link_libraries(fast_cpp_csv_parser_multi_pass_bench PRIVATE benchmark::benchmark)

    csv_bench_add_executable(csv_parser_fast_cpp_read_bench comparisons/read/csv_parser_fast_cpp_read_bench.cpp)
    target_include_directories(csv_parser_fast_cpp_read_bench PRIVATE "${FAST_CPP_CSV_PARSER_INCLUDE_DIR}")
    target_link_libraries(csv_parser_fast_cpp_read_bench PRIVATE csv benchmark::benchmark)
else()
    message(STATUS "Skipping fast-cpp-csv-parser benchmarks; set FAST_CPP_CSV_PARSER_INCLUDE_DIR or enable fetching.")
endif()

if(NOT GLAZE_INCLUDE_DIR)
    set(_GLAZE_FETCHED_DIR "${CMAKE_BINARY_DIR}/_deps/glaze-src/include")
    if(EXISTS "${_GLAZE_FETCHED_DIR}/glaze/csv.hpp")
        set(GLAZE_INCLUDE_DIR "${_GLAZE_FETCHED_DIR}")
    endif()
endif()

if(NOT GLAZE_INCLUDE_DIR AND CSV_BENCH_FETCH_GLAZE)
    FetchContent_Declare(
        glaze
        GIT_REPOSITORY https://github.com/stephenberry/glaze.git
        GIT_TAG v7.5.0
    )
    FetchContent_MakeAvailable(glaze)
    set(GLAZE_INCLUDE_DIR "${glaze_SOURCE_DIR}/include")
endif()

if(GLAZE_INCLUDE_DIR)
    target_include_directories(csv_parser_multi_pass_bench SYSTEM PRIVATE "${GLAZE_INCLUDE_DIR}")
    target_compile_definitions(csv_parser_multi_pass_bench PRIVATE CSV_BENCH_HAS_GLAZE=1)
    csv_bench_enable_cxx23(csv_parser_multi_pass_bench)

    if(TARGET csv_parser_fast_cpp_read_bench)
        target_include_directories(csv_parser_fast_cpp_read_bench PRIVATE "${GLAZE_INCLUDE_DIR}")
        target_compile_definitions(csv_parser_fast_cpp_read_bench PRIVATE CSV_BENCH_HAS_GLAZE=1)
        csv_bench_enable_cxx23(csv_parser_fast_cpp_read_bench)

        if(CSV_ENABLE_EXCEPTIONS AND CSV_COMPILER_HAS_EXCEPTIONS)
            csv_bench_add_executable(small_file_comparison comparisons/small_files/collect.cpp)
            target_include_directories(small_file_comparison SYSTEM PRIVATE
                "${FAST_CPP_CSV_PARSER_INCLUDE_DIR}" "${GLAZE_INCLUDE_DIR}")
            target_compile_definitions(small_file_comparison PRIVATE CSV_IO_NO_THREAD)
            target_link_libraries(small_file_comparison PRIVATE csv)
            csv_bench_enable_cxx23(small_file_comparison)
        endif()
    endif()

    csv_bench_add_executable(glaze_csv_read_bench comparisons/read/glaze_csv_read_bench.cpp)
    target_include_directories(glaze_csv_read_bench PRIVATE "${GLAZE_INCLUDE_DIR}")
    target_link_libraries(glaze_csv_read_bench PRIVATE benchmark::benchmark)
    csv_bench_enable_cxx23(glaze_csv_read_bench)

    csv_bench_add_executable(glaze_csv_multi_pass_bench comparisons/multi_pass/glaze_csv_multi_pass_bench.cpp)
    target_include_directories(glaze_csv_multi_pass_bench PRIVATE "${GLAZE_INCLUDE_DIR}")
    target_link_libraries(glaze_csv_multi_pass_bench PRIVATE benchmark::benchmark)
    csv_bench_enable_cxx23(glaze_csv_multi_pass_bench)
else()
    message(STATUS "Skipping Glaze CSV benchmarks; set GLAZE_INCLUDE_DIR or enable fetching.")
endif()

if(NOT RAPIDCSV_INCLUDE_DIR)
    set(_RAPIDCSV_FETCHED_DIR "${CMAKE_BINARY_DIR}/_deps/rapidcsv-src/src")
    if(EXISTS "${_RAPIDCSV_FETCHED_DIR}/rapidcsv.h")
        set(RAPIDCSV_INCLUDE_DIR "${_RAPIDCSV_FETCHED_DIR}")
    endif()
endif()

if(NOT RAPIDCSV_INCLUDE_DIR AND CSV_BENCH_FETCH_RAPIDCSV)
    FetchContent_Declare(
        rapidcsv
        GIT_REPOSITORY https://github.com/d99kris/rapidcsv.git
        GIT_TAG e6f23a075223a895f13f8b8079a98e9f4a0d1900
    )
    FetchContent_MakeAvailable(rapidcsv)
    set(RAPIDCSV_INCLUDE_DIR "${rapidcsv_SOURCE_DIR}/src")
endif()

if(RAPIDCSV_INCLUDE_DIR)
    target_include_directories(csv_parser_multi_pass_bench SYSTEM PRIVATE "${RAPIDCSV_INCLUDE_DIR}")
    target_compile_definitions(csv_parser_multi_pass_bench PRIVATE CSV_BENCH_HAS_RAPIDCSV=1)
    csv_bench_add_executable(dataframe_rapidcsv_roundtrip_bench comparisons/dataframe_roundtrip/dataframe_rapidcsv_roundtrip_bench.cpp)
    target_include_directories(dataframe_rapidcsv_roundtrip_bench PRIVATE "${RAPIDCSV_INCLUDE_DIR}")
    target_link_libraries(dataframe_rapidcsv_roundtrip_bench PRIVATE csv benchmark::benchmark)
else()
    message(STATUS "Skipping rapidcsv benchmarks; set RAPIDCSV_INCLUDE_DIR or enable fetching.")
endif()
