#include "bench_common.hpp"
#include "trade_collection_bench_common.hpp"

#include <csv.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

#if defined(CSV_BENCH_HAS_RUST_CSV)
extern "C" void* rust_csv_collect_trades(const char* utf8_path, std::size_t* row_count);
extern "C" void rust_csv_free_trades(void* trades);
#endif

namespace {
    const std::string& bench_file() {
        return csv_bench::input_path();
    }

    csv::CSVFormat bench_format() {
        csv::CSVFormat format;
        format.delimiter(',').header_row(0);
        return format;
    }

    std::vector<csv::CSVRow> materialize_csv_rows(const std::string& path) {
        csv::CSVReader reader(path, bench_format());
        std::vector<csv::CSVRow> rows;

        for (auto& row : reader) {
            rows.push_back(row);
        }

        return rows;
    }

    std::uint64_t run_csv_parser_multi_pass_etl(const std::vector<csv::CSVRow>& rows) {
        std::uint64_t amount_sum = 0;
        for (const auto& row : rows) {
            amount_sum += row[4].get<std::uint64_t>();
        }

        std::uint64_t quantity_sum = 0;
        std::uint64_t enabled_count = 0;
        for (const auto& row : rows) {
            quantity_sum += row[5].get<std::uint64_t>();
            enabled_count += row[6].get<csv::string_view>() == std::string_view("Y") ? 1u : 0u;
        }

        std::unordered_map<std::string_view, std::uint64_t> category_counts;
        category_counts.reserve(8);
        for (const auto& row : rows) {
            ++category_counts[row[3].get<csv::string_view>()];
        }

        std::uint64_t text_checksum = 0;
        for (const auto& row : rows) {
            const auto city = row[1].get<csv::string_view>();
            const auto note = row[7].get<csv::string_view>();
            text_checksum += static_cast<std::uint64_t>(city.size() * 3 + note.size());
            if (!city.empty()) {
                text_checksum += static_cast<unsigned char>(city.front());
            }
            if (!note.empty()) {
                text_checksum += static_cast<unsigned char>(note.front());
            }
        }

        std::uint64_t category_checksum = 0;
        for (const auto& entry : category_counts) {
            category_checksum += static_cast<std::uint64_t>(entry.first.size()) * entry.second;
        }

        return amount_sum + quantity_sum + enabled_count + text_checksum + category_checksum;
    }

    void BM_csv_parser_materialize_csvrow_8col(benchmark::State& state) {
        const auto& path = bench_file();
        const auto bytes = std::filesystem::file_size(path);
        std::size_t rows = 0;

        for (auto _ : state) {
            auto materialized = materialize_csv_rows(path);
            rows = materialized.size();
            benchmark::DoNotOptimize(materialized.data());
            benchmark::ClobberMemory();
        }

        csv_bench::set_items_processed(state, rows);
        csv_bench::set_bytes_processed(state, bytes);
    }

    void BM_csv_parser_multi_pass_csvrow_8col(benchmark::State& state) {
        const auto& path = bench_file();
        const auto bytes = std::filesystem::file_size(path);
        const auto rows = materialize_csv_rows(path);

        for (auto _ : state) {
            const auto checksum = run_csv_parser_multi_pass_etl(rows);

            benchmark::DoNotOptimize(checksum);
            benchmark::ClobberMemory();
        }

        csv_bench::set_items_processed(state, rows.size());
        csv_bench::set_bytes_processed(state, bytes);
    }

    void BM_csv_parser_materialize_and_multi_pass_csvrow_8col(benchmark::State& state) {
        const auto& path = bench_file();
        const auto bytes = std::filesystem::file_size(path);
        std::size_t rows = 0;

        for (auto _ : state) {
            auto materialized = materialize_csv_rows(path);
            rows = materialized.size();

            const auto checksum = run_csv_parser_multi_pass_etl(materialized);

            benchmark::DoNotOptimize(checksum);
            benchmark::ClobberMemory();
        }

        csv_bench::set_items_processed(state, rows);
        csv_bench::set_bytes_processed(state, bytes);
    }

    template<class Collect>
    void benchmark_trade_collection(benchmark::State& state, Collect collect) {
        const auto& path = bench_file();
        const auto bytes = std::filesystem::file_size(path);
        std::optional<std::size_t> rows;

        for (auto _ : state) {
            std::size_t collected_rows = 0;
            {
                auto collection = collect(path, collected_rows);
                state.PauseTiming();
                benchmark::DoNotOptimize(collection);
                benchmark::ClobberMemory();
            }
            if (rows && *rows != collected_rows) {
                throw std::runtime_error("Trade row count changed between iterations.");
            }
            rows = collected_rows;
            state.ResumeTiming();
        }

        state.counters["rows"] = static_cast<double>(rows.value_or(0));
        csv_bench::set_items_processed(state, rows.value_or(0));
        csv_bench::set_bytes_processed(state, bytes);
    }

    void BM_csv_parser_collect_trade_8col(benchmark::State& state) {
        const auto workers = static_cast<std::size_t>(state.range(0));
        const auto format = csv_bench::trade_collection_format(workers);

        benchmark_trade_collection(state, [&](const std::string& path, std::size_t& rows) {
            auto trades = csv_bench::collect_trades(path, format, workers);
            rows = trades.size();
            return trades;
        });
    }

#if defined(CSV_BENCH_HAS_RUST_CSV)
    void BM_rust_csv_collect_trade_8col(benchmark::State& state) {
        const auto utf8_path = std::filesystem::path(bench_file()).u8string();
        benchmark_trade_collection(state, [&](const std::string&, std::size_t& rows) {
            std::unique_ptr<void, decltype(&rust_csv_free_trades)> trades(
                rust_csv_collect_trades(reinterpret_cast<const char*>(utf8_path.c_str()), &rows),
                rust_csv_free_trades);
            if (!trades) {
                throw std::runtime_error("Rust CSV could not collect trades from the input file.");
            }
            return trades;
        });
    }
#endif

    BENCHMARK(BM_csv_parser_materialize_csvrow_8col)->UseRealTime()->Unit(benchmark::kMillisecond);
    BENCHMARK(BM_csv_parser_multi_pass_csvrow_8col)->UseRealTime()->Unit(benchmark::kMillisecond);
    BENCHMARK(BM_csv_parser_materialize_and_multi_pass_csvrow_8col)->UseRealTime()->Unit(benchmark::kMillisecond);
    BENCHMARK(BM_csv_parser_collect_trade_8col)
        ->Arg(1)
#if CSV_ENABLE_THREADS
        ->Arg(4)->Arg(12)
#endif
        ->UseRealTime()->Unit(benchmark::kMillisecond);
#if defined(CSV_BENCH_HAS_RUST_CSV)
    BENCHMARK(BM_rust_csv_collect_trade_8col)->UseRealTime()->Unit(benchmark::kMillisecond);
#endif
}

CSV_BENCHMARK_MAIN()
