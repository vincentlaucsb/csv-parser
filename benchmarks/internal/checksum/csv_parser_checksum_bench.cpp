#include "bench_common.hpp"
#include "field_checksum.hpp"
#include "scan_fields.hpp"
#include "trade_collection_bench_common.hpp"

#include <utility>

namespace {
    struct DecodedBytes {
        std::uint64_t total = 0;

        void add_field(std::string_view field) noexcept { total += field.size(); }
    };

    void BM_csv_parser_decoded_bytes_8col(benchmark::State& state) {
        const auto workers = static_cast<std::size_t>(state.range(0));
        const auto format = csv_bench::trade_collection_format(workers);
        const auto& path = csv_bench::input_path();
        const auto input_bytes = std::filesystem::file_size(path);
        std::optional<std::pair<std::uint64_t, std::uint64_t>> result;
        for (auto _ : state) {
            DecodedBytes decoded;
            const auto rows = csv_bench::scan_fields(path, format, workers, decoded);
            const auto current = std::pair{rows, decoded.total};
            if (result && *result != current) {
                throw std::runtime_error("CSV row count or decoded byte count changed between iterations.");
            }
            result = current;
        }

        if (result) {
            const auto [rows, decoded_bytes] = *result;
            state.counters["rows"] = static_cast<double>(rows);
            state.counters["decoded_bytes"] = static_cast<double>(decoded_bytes);
            csv_bench::set_items_processed(state, rows);
            csv_bench::set_bytes_processed(state, input_bytes);
        }
    }

    // All three timings include reader destruction and destruction of any retained trades.
    void BM_csv_parser_trade_checksum_row_8col(benchmark::State& state) {
        const auto workers = static_cast<std::size_t>(state.range(0));
        const auto format = csv_bench::trade_collection_format(workers);
        csv_bench::benchmark_checksum(state, [&](const std::string& path) {
            csv::CSVReader reader(path, format);
            csv_bench::check_workers(reader, workers);
            const auto note = reader.index_of("note");
            const auto quantity = reader.index_of("quantity");
            const auto amount = reader.index_of("amount");
            if (note < 0 || quantity < 0 || amount < 0) {
                throw std::runtime_error("CSV trade checksum requires note, quantity, and amount columns.");
            }

            csv_bench::Fnv64 hash;
            std::uint64_t rows = 0;
            csv::CSVRow row;
            while (reader.read_row(row)) {
                const auto note_value = row[note].get_sv();
                const auto quantity_value = row[quantity].get<int>();
                const auto amount_value = row[amount].get<double>();
                csv_bench::add_trade_checksum(hash, note_value, quantity_value, amount_value);
                ++rows;
            }
            return csv_bench::ChecksumResult{rows, hash.value()};
        });
    }

    void BM_csv_parser_trade_checksum_stream_8col(benchmark::State& state) {
        const auto workers = static_cast<std::size_t>(state.range(0));
        const auto format = csv_bench::trade_collection_format(workers);
        csv_bench::benchmark_checksum(state, [&](const std::string& path) {
            csv::CSVReader reader(path, format);
            csv_bench::check_workers(reader, workers);
            csv_bench::Fnv64 hash;
            std::uint64_t rows = 0;
            for (const auto& trade : reader.rows<csv_bench::Trade>()) {
                csv_bench::add_trade_checksum(hash, trade.note, trade.quantity, trade.amount);
                ++rows;
            }
            return csv_bench::ChecksumResult{rows, hash.value()};
        });
    }

    void BM_csv_parser_trade_checksum_vector_8col(benchmark::State& state) {
        const auto workers = static_cast<std::size_t>(state.range(0));
        const auto format = csv_bench::trade_collection_format(workers);
        csv_bench::benchmark_checksum(state, [&](const std::string& path) {
            const auto trades = csv_bench::collect_trades(path, format, workers);
            return csv_bench::ChecksumResult{trades.size(), csv_bench::trade_checksum(trades)};
        });
    }

    BENCHMARK(BM_csv_parser_decoded_bytes_8col)->Arg(1)
#if CSV_ENABLE_THREADS
        ->Arg(4)->Arg(12)
#endif
        ->UseRealTime()->Unit(benchmark::kMillisecond);
    BENCHMARK(BM_csv_parser_trade_checksum_row_8col)->Arg(1)
#if CSV_ENABLE_THREADS
        ->Arg(4)->Arg(12)
#endif
        ->UseRealTime()->Unit(benchmark::kMillisecond);
    BENCHMARK(BM_csv_parser_trade_checksum_stream_8col)->Arg(1)
#if CSV_ENABLE_THREADS
        ->Arg(4)->Arg(12)
#endif
        ->UseRealTime()->Unit(benchmark::kMillisecond);
    BENCHMARK(BM_csv_parser_trade_checksum_vector_8col)->Arg(1)
#if CSV_ENABLE_THREADS
        ->Arg(4)->Arg(12)
#endif
        ->UseRealTime()->Unit(benchmark::kMillisecond);
}
