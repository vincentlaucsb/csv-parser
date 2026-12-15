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

target_link_libraries(csv_module PUBLIC csv)

# MSVC imports inline conversions without their translation-unit-local
# lookup tables. Parse the classifier in each module consumer to supply
# those tables using the same floating-point backend as the library.
target_compile_options(csv_module INTERFACE
    "$<BUILD_INTERFACE:$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/FI${PROJECT_SOURCE_DIR}/include/external/classify_scalar.hpp>>"
)

add_library(csv::module ALIAS csv_module)

add_executable(csv_module_smoke
    ${PROJECT_SOURCE_DIR}/tests/compatibility/modules/smoke.cpp
)
target_link_libraries(csv_module_smoke PRIVATE csv::module)
target_compile_definitions(csv_module_smoke PRIVATE CSV_TEST_EXCEPTIONS=$<BOOL:${CSV_ENABLE_EXCEPTIONS}>)
