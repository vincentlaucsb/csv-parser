#include "bench_common.hpp"
#include "trade_collection_bench_common.hpp"

#include <csv.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace {
    const std::string& bench_file() {
        return csv_bench::input_path();
    }

    csv::CSVFormat bench_format() {
        csv::CSVFormat format;
        format.delimiter(',').header_row(0);
        return format;
    }

    // Keep the iterator workload comparable with historical count_rows results.
    void BM_csv_parser_mmap_count_rows(benchmark::State& state) {
        const auto& path = bench_file();
        const auto bytes = std::filesystem::file_size(path);
        std::size_t rows = 0;

        for (auto _ : state) {
            std::size_t current_rows = 0;
            csv::CSVReader reader(path, bench_format());
            for (auto& row : reader) {
                benchmark::DoNotOptimize(row.size());
                ++current_rows;
            }

            rows = current_rows;
        }

        csv_bench::set_items_processed(state, rows);
        csv_bench::set_bytes_processed(state, bytes);
    }

    void BM_csv_parser_mmap_count_rows_workers(benchmark::State& state) {
        const auto requested_workers = static_cast<std::size_t>(state.range(0));
        const auto& path = bench_file();
        const auto bytes = std::filesystem::file_size(path);
        const auto format = csv_bench::trade_collection_format(requested_workers);
        std::uint64_t rows = 0;
        std::uint64_t fields = 0;
        std::size_t workers = 0;
        std::size_t speculative_chunks = 0;

        for (auto _ : state) {
            std::uint64_t current_rows = 0;
            std::uint64_t current_fields = 0;

            csv::CSVReader reader(path, format);
            csv_bench::check_workers(reader, requested_workers);
            csv::CSVRow row;
            while (reader.read_row(row)) {
                ++current_rows;
                current_fields += row.size();
            }

            rows = current_rows;
            fields = current_fields;
            workers = reader.parse_worker_count();
            speculative_chunks = reader.speculative_diagnostics().chunks;
        }

        state.counters["rows"] = static_cast<double>(rows);
        state.counters["fields"] = static_cast<double>(fields);
        state.counters["workers"] = static_cast<double>(workers);
        state.counters["speculative_chunks"] = static_cast<double>(speculative_chunks);
        state.SetItemsProcessed(static_cast<std::int64_t>(state.iterations()) * static_cast<std::int64_t>(rows));
        csv_bench::set_bytes_processed(state, bytes);
    }

    void BM_csv_parser_mmap_read(benchmark::State& state) {
        const auto& path = bench_file();
        const auto bytes = std::filesystem::file_size(path);
        std::size_t rows = 0;

        for (auto _ : state) {
            std::uint64_t checksum = 0;
            std::size_t current_rows = 0;

            csv::CSVReader reader(path, bench_format());
            for (auto& row : reader) {
                auto id = row["id"].get<csv::string_view>();
                auto city = row["city"].get<csv::string_view>();
                auto note = row["note"].get<csv::string_view>();
                checksum += id.size() + city.size() + note.size();
                if (!id.empty()) checksum += static_cast<unsigned char>(id[0]);
                if (!note.empty()) checksum += static_cast<unsigned char>(note[0]);
                ++current_rows;
            }

            rows = current_rows;
            benchmark::DoNotOptimize(checksum);
        }

        csv_bench::set_items_processed(state, rows);
        csv_bench::set_bytes_processed(state, bytes);
    }

    void BM_csv_parser_mmap_positional_read(benchmark::State& state) {
        const auto& path = bench_file();
        const auto bytes = std::filesystem::file_size(path);
        std::size_t rows = 0;

        for (auto _ : state) {
            std::uint64_t checksum = 0;
            std::size_t current_rows = 0;

            csv::CSVReader reader(path, bench_format());
            for (auto& row : reader) {
                auto id = row[0].get<csv::string_view>();
                auto city = row[1].get<csv::string_view>();
                auto note = row[7].get<csv::string_view>();
                checksum += id.size() + city.size() + note.size();
                if (!id.empty()) checksum += static_cast<unsigned char>(id[0]);
                if (!note.empty()) checksum += static_cast<unsigned char>(note[0]);
                ++current_rows;
            }

            rows = current_rows;
            benchmark::DoNotOptimize(checksum);
        }

        csv_bench::set_items_processed(state, rows);
        csv_bench::set_bytes_processed(state, bytes);
    }

    BENCHMARK(BM_csv_parser_mmap_count_rows)->UseRealTime()->Unit(benchmark::kMillisecond);
    BENCHMARK(BM_csv_parser_mmap_count_rows_workers)->Arg(1)
#if CSV_ENABLE_THREADS
        ->Arg(4)->Arg(12)
#endif
        ->UseRealTime()->Unit(benchmark::kMillisecond);
    BENCHMARK(BM_csv_parser_mmap_positional_read)->UseRealTime()->Unit(benchmark::kMillisecond);
    BENCHMARK(BM_csv_parser_mmap_read)->UseRealTime()->Unit(benchmark::kMillisecond);
}

CSV_BENCHMARK_MAIN()
