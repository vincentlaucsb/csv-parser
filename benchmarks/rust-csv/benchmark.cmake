find_program(CSV_BENCH_CARGO cargo)
get_filename_component(rust_csv_cargo_dir "${CSV_BENCH_CARGO}" DIRECTORY)
find_program(CSV_BENCH_RUSTC rustc HINTS "${rust_csv_cargo_dir}")
if(NOT CSV_BENCH_CARGO OR NOT CSV_BENCH_RUSTC)
    message(FATAL_ERROR "CSV_BENCH_RUST_CSV requires Cargo and rustc.")
endif()

execute_process(COMMAND "${CSV_BENCH_RUSTC}" -vV OUTPUT_VARIABLE rust_csv_version)
string(REGEX MATCH "host: ([^ \r\n]+)" rust_csv_host_line "${rust_csv_version}")
if(NOT rust_csv_host_line)
    message(FATAL_ERROR "Could not determine the native Rust target for CSV_BENCH_RUST_CSV.")
endif()
set(rust_csv_host "${CMAKE_MATCH_1}")
set(rust_csv_target_dir "${CMAKE_CURRENT_BINARY_DIR}/rust-csv-target")
set(rust_csv_release_dir "${rust_csv_target_dir}/${rust_csv_host}/release")
set(rust_csv_library "${rust_csv_release_dir}/${CMAKE_SHARED_LIBRARY_PREFIX}rust_csv_bench_ffi${CMAKE_SHARED_LIBRARY_SUFFIX}")
if(WIN32)
    set(rust_csv_library "${rust_csv_release_dir}/rust_csv_bench_ffi.dll")
    if(rust_csv_host MATCHES "-windows-msvc$")
        set(rust_csv_implib "${rust_csv_library}.lib")
    elseif(rust_csv_host MATCHES "-windows-gnu$")
        set(rust_csv_implib "${rust_csv_release_dir}/librust_csv_bench_ffi.dll.a")
    else()
        message(FATAL_ERROR "CSV_BENCH_RUST_CSV requires a Windows MSVC or GNU Rust toolchain.")
    endif()
    # Relink and refresh the runtime copy even if only the DLL contents change.
    set(rust_csv_refresh_implib COMMAND "${CMAKE_COMMAND}" -E touch_nocreate "${rust_csv_implib}")
endif()

add_custom_command(
    OUTPUT "${rust_csv_library}" ${rust_csv_implib}
    COMMAND "${CSV_BENCH_CARGO}" build --release --locked --lib
        --manifest-path "${CMAKE_CURRENT_LIST_DIR}/Cargo.toml"
        --target-dir "${rust_csv_target_dir}" --target "${rust_csv_host}"
    ${rust_csv_refresh_implib}
    DEPENDS "${CMAKE_CURRENT_LIST_DIR}/Cargo.toml" "${CMAKE_CURRENT_LIST_DIR}/Cargo.lock"
        "${CMAKE_CURRENT_LIST_DIR}/src/lib.rs"
    VERBATIM
)
add_custom_target(csv_bench_rust_csv_build DEPENDS "${rust_csv_library}" ${rust_csv_implib})
add_library(rust_csv_bench_ffi SHARED IMPORTED)
set_target_properties(rust_csv_bench_ffi PROPERTIES IMPORTED_LOCATION "${rust_csv_library}")
if(WIN32)
    set_target_properties(rust_csv_bench_ffi PROPERTIES IMPORTED_IMPLIB "${rust_csv_implib}")
    add_custom_command(TARGET csv_parser_multi_pass_bench POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${rust_csv_library}"
            "$<TARGET_FILE_DIR:csv_parser_multi_pass_bench>"
        VERBATIM
    )
endif()
add_dependencies(csv_parser_multi_pass_bench csv_bench_rust_csv_build)
target_link_libraries(csv_parser_multi_pass_bench PRIVATE rust_csv_bench_ffi)
target_compile_definitions(csv_parser_multi_pass_bench PRIVATE CSV_BENCH_HAS_RUST_CSV=1)
