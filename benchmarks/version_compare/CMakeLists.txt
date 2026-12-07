cmake_minimum_required(VERSION 3.15)
project(csv_version_compare LANGUAGES CXX)

if(NOT EXISTS "${CSV_COMPARE_SOURCE}/include/csv.hpp")
    message(FATAL_ERROR "Set CSV_COMPARE_SOURCE to a csv-parser source directory")
endif()

set(CSV_CXX_STANDARD 20 CACHE STRING "C++ standard for both parser and benchmark")
set(CSV_ENABLE_THREADS ON CACHE BOOL "Enable parser workers")
set(CSV_FORCE_AVX2 ON CACHE BOOL "Enable AVX2 code generation")
add_subdirectory("${CSV_COMPARE_SOURCE}" csv-parser EXCLUDE_FROM_ALL)

add_executable(csv_version_count count.cpp)
target_compile_features(csv_version_count PRIVATE cxx_std_${CSV_CXX_STANDARD})
target_link_libraries(csv_version_count PRIVATE csv)
if(CSV_FORCE_AVX2 AND NOT CSV_NO_SIMD AND NOT MSVC)
    target_compile_options(csv_version_count PRIVATE -mavx2)
endif()
set_target_properties(csv_version_count PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_BINARY_DIR}/bin")
