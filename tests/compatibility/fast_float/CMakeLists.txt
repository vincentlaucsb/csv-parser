cmake_minimum_required(VERSION 3.15)
project(csv_fast_float_consumer LANGUAGES CXX)
enable_testing()

# Model an application that already uses fast_float, through either
# add_subdirectory/FetchContent or an installed CMake package.
if(APP_FAST_FLOAT_SOURCE)
    add_subdirectory("${APP_FAST_FLOAT_SOURCE}" app-fast-float)
endif()

set(CSV_BUILD_PROGRAMS OFF CACHE BOOL "")
set(CSV_BUILD_TESTS OFF CACHE BOOL "")
add_subdirectory("${CMAKE_CURRENT_LIST_DIR}/../../.." csv-library)
if(NOT APP_FAST_FLOAT_SOURCE)
    # Let csv-parser discover the installed package before the application does.
    find_package(FastFloat CONFIG REQUIRED)
endif()

foreach(order IN ITEMS csv_first app_first)
    add_executable(${order} consumer.cpp)
    target_link_libraries(${order} PRIVATE csv FastFloat::fast_float)
    target_compile_definitions(${order} PRIVATE APP_FAST_FLOAT_MAJOR=${APP_FAST_FLOAT_MAJOR})
    add_test(NAME ${order} COMMAND ${order})
endforeach()
target_compile_definitions(app_first PRIVATE APP_INCLUDE_FIRST=1)
