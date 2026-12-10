cmake_minimum_required(VERSION 3.28)

add_library(csv_module)

target_sources(csv_module
    PUBLIC
        FILE_SET CXX_MODULES FILES
            csv.cppm
)

target_compile_features(csv_module PUBLIC cxx_std_20)

target_include_directories(csv_module PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>
)

add_library(csv::module ALIAS csv_module)
