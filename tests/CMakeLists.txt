add_test(NAME csv_parser_dfa_loop
    COMMAND "${CMAKE_COMMAND}"
        "-DCSV_PARSER_CORE=${CSV_INCLUDE_DIR}internal/parser/core.hpp"
        -P "${CMAKE_CURRENT_SOURCE_DIR}/check_parser_dfa_loop.cmake")

include(FetchContent)

FetchContent_Declare(
  Catch2
  GIT_REPOSITORY https://github.com/catchorg/Catch2.git
  GIT_TAG v3.6.0
  GIT_SHALLOW TRUE
) 

if(NOT CSV_ENABLE_EXCEPTIONS)
    # Consistent framework behavior for assertions from no-exception test TUs.
    set(CATCH_CONFIG_DISABLE_EXCEPTIONS ON CACHE BOOL "" FORCE)
else()
    set(CATCH_CONFIG_DISABLE_EXCEPTIONS OFF CACHE BOOL "" FORCE)
endif()
FetchContent_MakeAvailable(Catch2)
if(MSVC AND NOT CSV_ENABLE_EXCEPTIONS)
    target_compile_options(Catch2 PRIVATE /EHsc)
    target_compile_options(Catch2WithMain PRIVATE /EHsc)
endif()

# Catch2's benchmark source files have -Wconversion hits; suppress on its targets
# so our global -Wconversion/-Werror don't fail Catch2's own compilation.
if(NOT MSVC)
    foreach(_catch2_target Catch2 Catch2WithMain)
        if(TARGET ${_catch2_target})
            target_compile_options(${_catch2_target} PRIVATE -Wno-conversion)
        endif()
    endforeach()
endif()

# Suppress warnings originating from Catch2 headers (they are not our code)
get_target_property(_catch2_inc Catch2::Catch2 INTERFACE_INCLUDE_DIRECTORIES)

# Build a matching copy of the library when the test and csv would
# otherwise have different class or inline function definitions.
function(add_csv_test_sources target)
    get_target_property(_csv_catch_sources csv SOURCES)
    get_target_property(_csv_source_root csv SOURCE_DIR)
    list(TRANSFORM _csv_catch_sources PREPEND "${_csv_source_root}/")
    target_sources(${target} PRIVATE ${_csv_catch_sources})
    target_include_directories(${target} PUBLIC "${CSV_INCLUDE_DIR}")
    target_link_libraries(${target} PUBLIC csv_float_backend)
    target_compile_definitions(${target} PUBLIC
        $<TARGET_PROPERTY:csv,INTERFACE_COMPILE_DEFINITIONS>)
    target_compile_options(${target} PUBLIC
        $<TARGET_PROPERTY:csv,INTERFACE_COMPILE_OPTIONS>)
    if(CSV_ENABLE_THREADS)
        target_link_libraries(${target} PUBLIC Threads::Threads)
    endif()
endfunction()

# Catch2 v3 upgrades its consumers to C++14. Do not mix standard-dependent
# inline definitions from those TUs with a C++11 library. The separate smoke
# consumer below still links the real C++11 target and uses no test framework.
set(_csv_catch_library csv)
if(CMAKE_CXX_STANDARD LESS 14)
    add_library(csv_catch_cxx14 STATIC)
    add_csv_test_sources(csv_catch_cxx14)
    set_target_properties(csv_catch_cxx14 PROPERTIES CXX_STANDARD 14)
    set(_csv_catch_library csv_catch_cxx14)
endif()

function(add_csv_parser_test_target target_name)
    cmake_parse_arguments(TEST "STANDALONE" "" "" ${ARGN})
    add_executable(${target_name} "")
    target_sources(${target_name}
        PRIVATE
            ${CSV_INCLUDE_DIR}/csv.hpp
            main.cpp
            ${TEST_UNPARSED_ARGUMENTS}
        )

    if(TEST_STANDALONE)
        add_csv_test_sources(${target_name})
    else()
        target_link_libraries(${target_name} PRIVATE ${_csv_catch_library})
    endif()
    target_link_libraries(${target_name} PRIVATE Catch2::Catch2WithMain)
    target_compile_definitions(${target_name} PRIVATE
        CSV_TEST_EXCEPTIONS=$<BOOL:${CSV_ENABLE_EXCEPTIONS}>)

    if(_catch2_inc)
        target_include_directories(${target_name} SYSTEM PRIVATE ${_catch2_inc})
    endif()

    # Emscripten: Catch2 uses __COUNTER__ (unsupported in emcc, flagged as C2y extension)
    if(EMSCRIPTEN)
        target_compile_options(${target_name} PRIVATE -Wno-c2y-extensions)
    endif()

    if(MSVC)
        # Workaround to enable debugging unit tests in Visual Studio
        add_custom_command(
            TARGET ${target_name} POST_BUILD
            COMMAND ${CMAKE_COMMAND}
                "-DCSV_TEST_SOURCE=${CSV_TEST_DIR}/data"
                "-DCSV_TEST_DESTINATION=$<TARGET_FILE_DIR:${target_name}>/tests/data"
                -P ${CSV_TEST_DIR}/shared/copy_test_data.cmake
            VERBATIM
        )
    endif()

    set(_csv_test_filters)
    if(ENABLE_CODE_COVERAGE)
        # Repeated stress loops add little line coverage and become brittle
        # under instrumentation. Normal and sanitizer jobs still run them.
        list(APPEND _csv_test_filters "~[stress]")
    endif()

    add_test(
        NAME ${target_name}
        COMMAND ${target_name} ${_csv_test_filters} --verbosity high --durations yes
        WORKING_DIRECTORY ${CSV_ROOT_DIR}
    )
endfunction()

# Catch2 v3 requires C++14. This separate consumer really uses the requested
# standard, including C++11, and checks cross-TU linkage.
add_executable(csv_error_api_smoke
    compatibility/explicit_errors/smoke.cpp
    compatibility/explicit_errors/error_storage.cpp
    compatibility/explicit_errors/second.cpp)
target_link_libraries(csv_error_api_smoke PRIVATE csv)
target_compile_definitions(csv_error_api_smoke PRIVATE
    CSV_TEST_EXCEPTIONS=$<BOOL:${CSV_ENABLE_EXCEPTIONS}>
    CSV_TEST_CXX_STANDARD=${CMAKE_CXX_STANDARD})
if(CMAKE_CXX_STANDARD GREATER_EQUAL 23)
    target_compile_definitions(csv_error_api_smoke PRIVATE CSV_TEST_EXPECT_EXPECTED=1)
endif()
add_test(NAME csv_error_api_smoke COMMAND csv_error_api_smoke)

add_executable(csv_writer_precision_smoke
    compatibility/writer_precision/main.cpp
    compatibility/writer_precision/second.cpp)
target_link_libraries(csv_writer_precision_smoke PRIVATE csv)
add_test(NAME csv_writer_precision_smoke COMMAND csv_writer_precision_smoke)

if(CSV_ENABLE_MODULE)
    add_test(NAME csv_module_smoke COMMAND $<TARGET_FILE:csv_module_smoke>)
endif()

# Category suites run their checked cases in both compiler modes. Exception-only
# cases in these files remain guarded; additional legacy-only files follow below.
add_csv_parser_test_target(csv_test
    bound_reads/test_bound_reads.cpp
    bound_reads/test_dense_strings.cpp
    bound_reads/test_quote_views.cpp
    bound_reads/test_typed_reads.cpp
    bound_reads/test_speculative_reads.cpp
    parser/test_bolt_on.cpp
    test_csv_field.cpp
    test_csv_format.cpp
    test_csv_row.cpp
    test_row_callback.cpp
    test_csv_row_json.cpp
    test_csv_ranges.cpp
    test_error_handling.cpp
    test_guess_csv.cpp
    test_read_csv.cpp
    test_read_csv_file.cpp
    test_speculative_parser.cpp
    test_stream_sources.cpp
)

if(CSV_ENABLE_THREADS)
    # Only this executable and its private library sources see the probe.
    add_csv_parser_test_target(csv_scheduler_test STANDALONE test_scheduler.cpp)
    target_compile_definitions(csv_scheduler_test PRIVATE CSV_TEST_SCHEDULER_ALLOCATIONS=1)
    # Explicit error builds request csv_test and run every registered test.
    add_dependencies(csv_test csv_scheduler_test)
endif()

if(MSVC)
    # AddressSanitizer can push the binding tests past the COFF section limit.
    target_compile_options(csv_test PRIVATE /bigobj)
endif()

if(CSV_ENABLE_EXCEPTIONS)
target_sources(csv_test PRIVATE
    test_col_names.cpp
    test_csv_delimiter.cpp
    test_csv_iterator.cpp
    test_csv_row_offsets.cpp
    test_data_type.cpp
    test_edge_cases_large_rows.cpp
    test_indexed_task_pool.cpp
    test_parser_edge_cases.cpp
    test_raw_csv_data.cpp
    test_round_trip.cpp
)

if(NOT CSV_NO_SIMD)
    target_sources(csv_test PRIVATE test_basic_csv_parser_simd.cpp)
endif()

if(CSV_ENABLE_THREADS)
    target_sources(csv_test PRIVATE test_threadsafe_deque_race.cpp)
endif()
endif()

add_csv_parser_test_target(csv_write_test
    test_write_csv.cpp
)

# Catch2 requires C++14. Build the add-on in C++11 jobs as well, and link
# its runtime tests where Catch2 can use the same standard as the library.
if(TARGET csv_indexed AND CMAKE_CXX_STANDARD GREATER_EQUAL 14)
    add_csv_parser_test_target(csv_indexed_test
        document/test_indexed_csv.cpp
        document/test_indexed_save.cpp
        document/test_document.cpp
    )
    target_link_libraries(csv_indexed_test PRIVATE csv_indexed)
endif()

add_csv_parser_test_target(data_frame_test
    data_frame/test_data_frame.cpp
    data_frame/test_data_frame_dirty.cpp
    data_frame/test_data_frame_etl.cpp
)
