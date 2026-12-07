#include "bench_common.hpp"
#include "field_checksum.hpp"
#include "trade_collection_bench_common.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <optional>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {
    constexpr std::size_t column_count = 8;
    using Column = csv::DataFrame<>::column_type;

    struct ChecksumSettings {
        explicit ChecksumSettings(const benchmark::State& state)
            : parser_workers(static_cast<std::size_t>(state.range(0))),
              read_ahead_requested(state.range(1) != 0),
              format(csv_bench::trade_collection_format(parser_workers)) {
            format.read_ahead(read_ahead_requested);
        }

        csv::CSVReader open(const std::string& path) const {
            csv::CSVReader reader(path, format);
            csv_bench::check_workers(reader, parser_workers);
            if (reader.get_col_names().size() != column_count) {
                throw std::runtime_error("CSV checksum input must have an eight-column header.");
            }
            return reader;
        }

        void record_counters(benchmark::State& state, std::optional<std::size_t> executor_workers = {}) const {
            const auto workers = executor_workers.value_or(0);
            // DataFrameExecutor runs inline if the pool has at most one worker or
            // at least as many workers as there are column tasks.
            const auto effective_workers = workers > 1 && workers < column_count ? workers : 1;
            state.counters["parser_workers"] = static_cast<double>(parser_workers);
            state.counters["read_ahead_requested"] = read_ahead_requested;
            // Reports whether the mode is enabled. Individual windows can still finish before a prefetch.
            state.counters["read_ahead_effective"] = read_ahead_requested && parser_workers > 1;
            state.counters["executor_workers_configured"] = static_cast<double>(workers);
            state.counters["executor_workers_effective"] = executor_workers ? static_cast<double>(effective_workers) : 0;
            state.counters["executor_background_threads"] = workers > 1 ? static_cast<double>(workers) : 0;
        }

        std::size_t parser_workers;
        bool read_ahead_requested;
        csv::CSVFormat format;
    };

    // Match the published row loop so read-ahead is the only setting varied in each pair.
    void BM_csv_parser_checksum_row_ahead_8col(benchmark::State& state) {
        const ChecksumSettings settings(state);
        csv_bench::benchmark_checksum(state, [&](const std::string& path) {
            auto reader = settings.open(path);
            csv_bench::Fnv64 hash;
            csv::CSVRow row;
            while (reader.read_row(row)) {
                for (auto field : row.to_sv_range()) {
                    hash.add_field(field);
                }
            }
            return csv_bench::ChecksumResult{reader.n_rows(), hash.value()};
        });
        settings.record_counters(state);
    }

    template<bool BufferFields>
    struct RowMajorChecksum {
        using ColumnState = std::conditional_t<BufferFields, std::vector<csv::string_view>, Column>;

        void read(const Column& column, ColumnState& values) {
            const auto rows = column.size();
            if constexpr (BufferFields) {
                values.reserve(rows);
                for (std::size_t row = 0; row < rows; ++row) {
                    values.push_back(column.get_sv(row));
                }
            } else {
                values = column;
            }

            // The last callback acquires every column's writes and folds all
            // fields in file order while the batch is alive.
            if (completed.fetch_add(1, std::memory_order_acq_rel) + 1 == columns.size()) {
                for (std::size_t row = 0; row < rows; ++row) {
                    for (const auto& batch_column : columns) {
                        if constexpr (BufferFields) {
                            hash.add_field(batch_column[row]);
                        } else {
                            hash.add_field(batch_column.get_sv(row));
                        }
                    }
                }
                for (auto& batch_column : columns) {
                    if constexpr (BufferFields) {
                        batch_column.clear();
                    } else {
                        batch_column = {};
                    }
                }
                completed.store(0, std::memory_order_relaxed);
            }
        }

        std::uint64_t checksum() const { return hash.value(); }

        std::vector<ColumnState> columns = std::vector<ColumnState>(column_count);
        csv_bench::Fnv64 hash;
        std::atomic<std::size_t> completed{0};
    };

    struct IndependentColumnChecksums {
        using ColumnState = csv_bench::Fnv64;

        void read(const Column& column, ColumnState& hash) {
            auto local = hash;
            const auto rows = column.size();
            for (std::size_t row = 0; row < rows; ++row) {
                local.add_field(column.get_sv(row));
            }
            hash = local;
        }

        std::uint64_t checksum() const {
            csv_bench::Fnv64 hash;
            for (const auto& column : columns) {
                hash.add_u64(column.value());
            }
            return hash.value();
        }

        std::vector<ColumnState> columns = std::vector<ColumnState>(column_count);
    };

    template<class Checksum, bool StockExecutor = false>
    void benchmark_chunk_checksum(benchmark::State& state) {
        const ChecksumSettings settings(state);
        std::optional<std::size_t> executor_workers;
        csv_bench::benchmark_checksum(state, [&](const std::string& path) {
            auto reader = settings.open(path);
            // Eight tasks would run inline with eight executor workers, so
            // leave at least one more task than configured workers.
            auto executor = StockExecutor ? csv::DataFrameExecutor() : csv::DataFrameExecutor(
                std::min(settings.parser_workers, column_count - 1));
            executor_workers = executor.worker_count();
            Checksum checksum;
            csv::chunk_parallel_apply(reader, executor, checksum.columns,
                [&checksum](const auto& column, auto& column_state) { checksum.read(column, column_state); });
            return csv_bench::ChecksumResult{reader.n_rows(), checksum.checksum()};
        });
        settings.record_counters(state, executor_workers);
    }

    bool chunk_checksum_enabled() {
#if defined(_MSC_VER)
        char value[2];
        std::size_t length = 0;
        return getenv_s(&length, value, sizeof(value), "CSV_BENCH_CHUNK_CHECKSUM") == 0
            && length == sizeof(value) && value[0] == '1';
#else
        const auto* value = std::getenv("CSV_BENCH_CHUNK_CHECKSUM");
        return value && std::string_view(value) == "1";
#endif
    }

    void register_checksum(const char* name, void (*run)(benchmark::State&)) {
        auto* entry = benchmark::RegisterBenchmark(name, run);
        entry->Args({1, 0})->Args({1, 1});
#if CSV_ENABLE_THREADS
        for (const auto workers : {4, 8, 12}) {
            entry->Args({workers, 0})->Args({workers, 1});
        }
#endif
        entry->UseRealTime()->Unit(benchmark::kMillisecond);
    }

    const bool registered = [] {
        if (!chunk_checksum_enabled()) {
            return false;
        }
        register_checksum("BM_csv_parser_checksum_row_ahead_8col", BM_csv_parser_checksum_row_ahead_8col);
        register_checksum("BM_csv_parser_checksum_chunk_row_major_8col",
            benchmark_chunk_checksum<RowMajorChecksum<true>>);
        register_checksum("BM_csv_parser_checksum_chunk_direct_8col",
            benchmark_chunk_checksum<RowMajorChecksum<false>>);
        register_checksum("BM_csv_parser_checksum_chunk_columns_8col",
            benchmark_chunk_checksum<IndependentColumnChecksums>);
#if CSV_ENABLE_THREADS
        benchmark::RegisterBenchmark("BM_csv_parser_checksum_chunk_columns_default_8col",
            benchmark_chunk_checksum<IndependentColumnChecksums, true>)
            ->Args({12, 0})->Args({12, 1})->UseRealTime()->Unit(benchmark::kMillisecond);
#endif
        return true;
    }();
}
