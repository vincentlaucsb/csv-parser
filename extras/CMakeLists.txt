add_library(csv_indexed STATIC
    document/csv_document.cpp
    document/csv_indexed.cpp
    document/paging.cpp
    document/save.cpp
    document/io.hpp
    document/state.hpp
)
target_include_directories(csv_indexed PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(csv_indexed PUBLIC cxx_std_11)
target_link_libraries(csv_indexed PUBLIC csv)
