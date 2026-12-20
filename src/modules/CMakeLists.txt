cmake_minimum_required(VERSION 3.28)

function(csv_add_module target source library)
    add_library(${target} STATIC)
    target_sources(${target} PUBLIC FILE_SET CXX_MODULES FILES ${source})
    target_compile_features(${target} PUBLIC cxx_std_20)
    target_link_libraries(${target} PUBLIC ${library})

    # MSVC imports inline conversions without their translation-unit-local
    # lookup tables. Parse the classifier in each module consumer to supply
    # those tables using the same floating-point backend as the library.
    target_compile_options(${target} INTERFACE
        "$<BUILD_INTERFACE:$<$<COMPILE_LANG_AND_ID:CXX,MSVC>:/FI${PROJECT_SOURCE_DIR}/include/external/classify_scalar.hpp>>"
    )
    if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU"
            AND CMAKE_CXX_COMPILER_VERSION MATCHES "^16[.]")
        # GCC 16 on MinGW emits duplicate definitions for imported inline
        # lookup tables. LTO coalesces them before generating COFF objects.
        target_compile_options(${target} INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:-flto>")
    endif()
endfunction()

function(csv_module_smoke target source)
    if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
        add_executable(${target}_smoke ${PROJECT_SOURCE_DIR}/tests/compatibility/modules/${source})
        target_link_libraries(${target}_smoke PRIVATE ${target})
        target_compile_definitions(${target}_smoke PRIVATE CSV_TEST_EXCEPTIONS=$<BOOL:${CSV_ENABLE_EXCEPTIONS}>)
    endif()
endfunction()

if(CSV_ENABLE_MODULE)
    csv_add_module(csv_module csv.cppm csv)
    add_library(csv::module ALIAS csv_module)
    csv_module_smoke(csv_module smoke.cpp)
endif()

if(CSV_ENABLE_READER_MODULE)
    csv_add_module(csv_reader_module csv.reader.cppm csv_reader)
    add_library(csv::reader_module ALIAS csv_reader_module)
    csv_module_smoke(csv_reader_module reader.cpp)
endif()
