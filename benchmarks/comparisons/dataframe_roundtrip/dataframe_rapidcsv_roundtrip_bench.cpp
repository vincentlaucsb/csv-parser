#include "bench_common.hpp"

#include <csv.hpp>
#include <rapidcsv.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace {
    constexpr auto city = "Newark";
    constexpr auto note = "edited, \"quoted\"";

    // Keep document destruction inside the timed iteration for both libraries.
    template<class Run>
    void measure(benchmark::State& state, const char* filename, Run run) {
        const auto& path = csv_bench::input_path();
        const auto bytes = std::filesystem::file_size(path);
        const auto output = (std::filesystem::temp_directory_path() / filename).string();
        std::size_t rows = 0;
        for (auto _ : state) {
            rows = run(path, output);
            benchmark::DoNotOptimize(rows);
            benchmark::ClobberMemory();
        }
        state.counters["rows"] = static_cast<double>(rows);
        csv_bench::set_items_processed(state, rows);
        csv_bench::set_bytes_processed(state, bytes);
    }

    template<bool Save>
    void dataframe(benchmark::State& state) {
        const auto workers = static_cast<std::size_t>(state.range(0));
        csv::CSVFormat format;
        format.delimiter(',').header_row(0).threading(workers > 1)
            .speculative_parallel_threads(workers).speculative_parallel_min_bytes(0);
        std::size_t chunks = 0;
        measure(state, "csv_parser_dataframe_roundtrip_bench.csv", [&](const auto& path, const auto& output) {
            csv::CSVReader reader(path, format);
            csv::DataFrame<> frame(reader);
            if constexpr (Save) {
                frame[0]["city"] = city;
                frame[0]["note"] = note;
                csv::CSVWriter<std::ofstream>{output} << frame;
            }
            chunks = reader.speculative_diagnostics().chunks;
            return frame.size();
        });
        state.counters["speculative_chunks"] = static_cast<double>(chunks);
    }

    template<bool Save>
    void rapid(benchmark::State& state) {
        measure(state, "rapidcsv_document_roundtrip_bench.csv", [](const auto& path, const auto& output) {
            rapidcsv::Document document(path, rapidcsv::LabelParams(0, -1),
                rapidcsv::SeparatorParams(',', false, rapidcsv::sPlatformHasCR, true));
            if constexpr (Save) {
                document.SetCell<std::string>("city", 0, city);
                document.SetCell<std::string>("note", 0, note);
                document.Save(output);
            }
            return document.GetRowCount();
        });
    }

    BENCHMARK_TEMPLATE(dataframe, false)->Name("BM_csv_parser_dataframe_load")
        ->Arg(1)
#if CSV_ENABLE_THREADS
        ->Arg(12)
#endif
        ->UseRealTime()->Unit(benchmark::kMillisecond);
    BENCHMARK_TEMPLATE(dataframe, true)->Name("BM_csv_parser_dataframe_load_and_csvwriter_save")
        ->Arg(1)
#if CSV_ENABLE_THREADS
        ->Arg(12)
#endif
        ->UseRealTime()->Unit(benchmark::kMillisecond);
    BENCHMARK_TEMPLATE(rapid, false)->Name("BM_rapidcsv_document_load")
        ->UseRealTime()->Unit(benchmark::kMillisecond);
    BENCHMARK_TEMPLATE(rapid, true)->Name("BM_rapidcsv_document_load_and_save")
        ->UseRealTime()->Unit(benchmark::kMillisecond);
}

CSV_BENCHMARK_MAIN()
