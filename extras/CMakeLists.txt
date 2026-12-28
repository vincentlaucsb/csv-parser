add_library(csv_indexed STATIC csv_indexed.cpp indexed_data_frame.cpp)
target_include_directories(csv_indexed PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(csv_indexed PUBLIC cxx_std_11)
target_link_libraries(csv_indexed PUBLIC csv)
