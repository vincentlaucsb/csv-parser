#include "bench_common.hpp"

#include <csv.hpp>
#include <rapidcsv.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

namespace {
    constexpr auto city = "Newark";
    constexpr auto note = "edited, \"quoted\"";

    // Take the split while the document is live. Returning from run()
    // closes the output and destroys the document before the final tick.
    template<class Run>
    void measure(benchmark::State& state, const char* filename, Run run) {
        const auto& path = csv_bench::input_path();
        const auto bytes = std::filesystem::file_size(path);
        const auto output = (std::filesystem::temp_directory_path() / filename).string();
        std::size_t rows = 0;
        using Clock = std::chrono::steady_clock;
        using Milliseconds = std::chrono::duration<double, std::milli>;
        Milliseconds load{}, remainder{};
        for (auto _ : state) {
            Clock::time_point loaded;
            const auto start = Clock::now();
            rows = run(path, output, loaded);
            const auto end = Clock::now();
            load += loaded - start;
            remainder += end - loaded;
            state.SetIterationTime(std::chrono::duration<double>(end - start).count());
            benchmark::DoNotOptimize(rows);
            benchmark::ClobberMemory();
        }
        state.counters["load_ms"] = {load.count(), benchmark::Counter::kAvgIterations};
        state.counters["edit_save_teardown_ms"] = {remainder.count(), benchmark::Counter::kAvgIterations};
        state.counters["rows"] = static_cast<double>(rows);
        csv_bench::set_items_processed(state, rows);
        csv_bench::set_bytes_processed(state, bytes);
    }

    void dataframe(benchmark::State& state) {
        const auto workers = static_cast<std::size_t>(state.range(0));
        csv::CSVFormat format;
        format.delimiter(',').header_row(0).threading(workers > 1)
            .speculative_parallel_threads(workers).speculative_parallel_min_bytes(0);
        std::size_t chunks = 0;
        measure(state, "csv_parser_dataframe_roundtrip_bench.csv", [&](const auto& path, const auto& output, auto& loaded) {
            csv::CSVReader reader(path, format);
            csv::DataFrame<> frame(reader);
            loaded = std::chrono::steady_clock::now();
            frame[0]["city"] = city;
            frame[0]["note"] = note;
            csv::CSVWriter<std::ofstream>{output} << frame;
            chunks = reader.speculative_diagnostics().chunks;
            return frame.size();
        });
        state.counters["speculative_chunks"] = static_cast<double>(chunks);
    }

    void rapid(benchmark::State& state) {
        measure(state, "rapidcsv_document_roundtrip_bench.csv", [](const auto& path, const auto& output, auto& loaded) {
            rapidcsv::Document document(path, rapidcsv::LabelParams(0, -1),
                rapidcsv::SeparatorParams(',', false, rapidcsv::sPlatformHasCR, true));
            loaded = std::chrono::steady_clock::now();
            document.SetCell<std::string>("city", 0, city);
            document.SetCell<std::string>("note", 0, note);
            document.Save(output);
            return document.GetRowCount();
        });
    }

    BENCHMARK(dataframe)->Name("BM_csv_parser_dataframe_load_and_csvwriter_save")
        ->Arg(1)
#if CSV_ENABLE_THREADS
        ->Arg(12)
#endif
        ->UseManualTime()->Unit(benchmark::kMillisecond);
    BENCHMARK(rapid)->Name("BM_rapidcsv_document_load_and_save")
        ->UseManualTime()->Unit(benchmark::kMillisecond);
}

CSV_BENCHMARK_MAIN()
