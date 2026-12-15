cmake_minimum_required(VERSION 3.20)

if(NOT CSV_ENABLE_EXCEPTIONS)
    message(FATAL_ERROR "The benchmark chart generator requires C++ exceptions")
endif()
# The library and generator share csv::string_view across translation units.
if(CMAKE_CXX_STANDARD LESS 17)
    message(FATAL_ERROR "The benchmark chart generator requires the CSV library to use C++17 or higher")
endif()

include(FetchContent)
FetchContent_Declare(nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG 55f93686c01528224f448c19128836e7df245f72 # v3.12.0
)
FetchContent_Declare(svgplot
    GIT_REPOSITORY https://github.com/vincentlaucsb/svgplot.git
    GIT_TAG 63b69a268cbe90cacbfd46f0ca3982ce65bd5556 # 2.4.0
    # Use only the headers. svgplot's examples and tests have their own dependencies.
    SOURCE_SUBDIR include
)
FetchContent_MakeAvailable(nlohmann_json svgplot)

add_executable(render_benchmark_charts render_benchmark_charts.cpp)
set_target_properties(render_benchmark_charts PROPERTIES CXX_STANDARD 23)
target_include_directories(render_benchmark_charts SYSTEM PRIVATE
    "${svgplot_SOURCE_DIR}/include"
    "${svgplot_SOURCE_DIR}/third_party/svg"
)
target_link_libraries(render_benchmark_charts PRIVATE csv nlohmann_json::nlohmann_json)
if(MINGW)
    target_link_options(render_benchmark_charts PRIVATE -municode)
endif()

add_custom_target(generate_benchmark_charts
    COMMAND render_benchmark_charts
    WORKING_DIRECTORY "${CSV_ROOT_DIR}"
    VERBATIM
)
