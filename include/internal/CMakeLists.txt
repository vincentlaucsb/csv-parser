set(_reader_sources
		col_names.cpp
		col_names.hpp
		common.hpp
		csv_format.hpp
		csv_format.cpp
		csv_exceptions.hpp
		csv_error.hpp
		csv_binding.hpp
		reflection/metadata.hpp
		reflection/traits.hpp
		reflection/visitation.hpp
		reader_queue.hpp
		simd/scan.hpp
		simd/blocks.hpp
		simd/quotes.hpp
		parser/core.hpp
		parser/bound_row.hpp
		parser/callback_batch.hpp
		parser/driver.hpp
		parser/driver.cpp
		parser/guessing.cpp
		parser/window_parser.hpp
		parser/scheduler.hpp
		source/window.hpp
		source/mmap.hpp
		source/mmap.cpp
		source/stream.hpp
		source/string_view_stream.hpp
		speculative/chunks.hpp
		speculative/chunk_parser.hpp
		speculative/diagnostics.hpp
		speculative/parallel_parser.hpp
		speculative/scanner.hpp
		speculative/validator.hpp
		csv_reader.hpp
		csv_callback.hpp
		csv_reader.cpp
		iterator.hpp
		csv_row.hpp
		csv_row.cpp
		data_type.hpp
		memory/quote_arena.hpp
		raw_csv_data.hpp
		row_deque.hpp
		single_thread_deque.hpp
		thread_safe_deque.hpp
	)

# Keep the full source list on csv for fuzzing and C++11 compatibility.
set(_csv_sources ${_reader_sources} csv_utility.cpp csv_utility.hpp csv_writer.hpp)
add_library(csv STATIC ${_csv_sources})
add_library(csv_no_simd STATIC EXCLUDE_FROM_ALL ${_csv_sources})

function(csv_configure_library target scalar_only)
    if(scalar_only)
        target_compile_definitions(${target} PUBLIC CSV_NO_SIMD=1)
    elseif(MSVC AND CSV_TARGET_X86)
        target_compile_options(${target} PUBLIC /arch:AVX2)
    endif()
    if(CSV_ENABLE_THREADS)
        target_compile_definitions(${target} PUBLIC CSV_ENABLE_THREADS=1)
        target_link_libraries(${target} PRIVATE Threads::Threads)
    else()
        target_compile_definitions(${target} PUBLIC CSV_ENABLE_THREADS=0)
    endif()
    target_include_directories(${target} INTERFACE ../)
    target_link_libraries(${target} PUBLIC csv_float_backend)
    csv_configure_exceptions(${target} PUBLIC)
endfunction()

csv_configure_library(csv ${CSV_NO_SIMD})
csv_configure_library(csv_no_simd ON)

if(CSV_ENABLE_READER_MODULE)
    # csv_utility.cpp includes DataFrame and its writer dependencies.
    add_library(csv_reader STATIC ${_reader_sources})
    csv_configure_library(csv_reader ${CSV_NO_SIMD})
    target_compile_features(csv_reader PUBLIC cxx_std_20)
    if(NOT CSV_ENABLE_MODULE AND NOT CSV_DEVELOPER)
        set_target_properties(csv PROPERTIES EXCLUDE_FROM_ALL TRUE)
    endif()
endif()
