#include "bench_common.hpp"
#include "comparison_commands.hpp"
#ifdef CSV_BENCH_HAS_ARROW
#include "arrow_reader.hpp"
#endif
#include "trade_collection_bench_common.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#if defined(CSV_BENCH_HAS_STRASSER)
#include <csv.h>
#endif

#if defined(CSV_BENCH_HAS_GLAZE)
#include "glaze_csv_bench_common.hpp"

template<>
struct glz::meta<csv_bench::Trade> {
    using Trade = csv_bench::Trade;
    static constexpr auto skip = [](Trade&) { return glz::skip{}; };
    static constexpr auto value = glz::object(
        "note", &Trade::note, "quantity", &Trade::quantity, "amount", &Trade::amount,
        "id", skip, "city", skip, "state", skip, "category", skip, "flag", skip);
};
#endif

#if defined(CSV_BENCH_HAS_RUST_CSV)
extern "C" void* rust_csv_collect_trades(const char* utf8_path, std::size_t* row_count);
extern "C" void rust_csv_free_trades(void* trades);
#endif

#if defined(CSV_BENCH_HAS_ZSV)
#include "zsv_bench_common.hpp"
#endif

namespace {
    const std::string& bench_file() {
        return csv_bench::input_path();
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

    template<class Collect>
    void benchmark_cpp_trade_collection(benchmark::State& state, Collect collect) {
        benchmark_trade_collection(state, [&](const std::string& path, std::size_t& rows) {
            auto trades = collect(path);
            rows = trades.size();
            return trades;
        });
    }

#ifdef CSV_BENCH_HAS_ARROW
    void BM_arrow_collect_trade_8col(benchmark::State& state) {
        benchmark_cpp_trade_collection(state, [&](const std::string& path) {
            return csv_bench::arrow_trades(path, static_cast<int>(state.range(0)));
        });
    }
    BENCHMARK(BM_arrow_collect_trade_8col)->Arg(1)->Arg(4)->Arg(12)
        ->UseRealTime()->Unit(benchmark::kMillisecond);
#endif

    void BM_csv_parser_collect_trade_8col(benchmark::State& state) {
        const auto workers = static_cast<std::size_t>(state.range(0));
        const auto format = csv_bench::trade_collection_format(workers);

        benchmark_cpp_trade_collection(state, [&](const std::string& path) {
            return csv_bench::collect_trades(path, format, workers);
        });
    }

    template<class Row, bool DirectVector>
    void benchmark_batch(benchmark::State& state, bool guess = false) {
        const auto workers = static_cast<std::size_t>(state.range(0));
        const auto format = csv_bench::trade_collection_format(workers, guess);
        benchmark_cpp_trade_collection(state, [&](const std::string& path) {
            return csv_bench::collect_batch<Row, DirectVector>(path, format, workers);
        });
    }

    void BM_csv_parser_collect_trade_chunk_guess_8col(benchmark::State& state) {
        benchmark_batch<csv_bench::Trade, false>(state, true);
    }

    void BM_csv_parser_collect_trade_vector_guess_8col(benchmark::State& state) {
        benchmark_batch<csv_bench::Trade, true>(state, true);
    }

    void BM_csv_parser_collect_csvrow_chunk_guess_8col(benchmark::State& state) {
        benchmark_batch<csv::CSVRow, false>(state, true);
    }

    void BM_csv_parser_collect_csvrow_vector_guess_8col(benchmark::State& state) {
        benchmark_batch<csv::CSVRow, true>(state, true);
    }

    void BM_csv_parser_collect_trade_chunk_8col(benchmark::State& state) {
        benchmark_batch<csv_bench::Trade, false>(state);
    }

    void BM_csv_parser_collect_trade_vector_8col(benchmark::State& state) {
        benchmark_batch<csv_bench::Trade, true>(state);
    }

    void BM_csv_parser_collect_csvrow_chunk_8col(benchmark::State& state) {
        benchmark_batch<csv::CSVRow, false>(state);
    }

    void BM_csv_parser_collect_csvrow_vector_8col(benchmark::State& state) {
        benchmark_batch<csv::CSVRow, true>(state);
    }

#if defined(CSV_BENCH_HAS_STRASSER)
    std::vector<csv_bench::Trade> collect_strasser_trades(const std::string& path) {
        io::CSVReader<3, io::trim_chars<>, io::double_quote_escape<',', '"'>> reader(path);
        reader.read_header(io::ignore_extra_column, "note", "quantity", "amount");
        std::vector<csv_bench::Trade> trades;
        for (;;) {
            csv_bench::Trade trade;
            if (!reader.read_row(trade.note, trade.quantity, trade.amount)) {
                return trades;
            }
            trades.push_back(std::move(trade));
        }
    }

    void BM_strasser_collect_trade_8col(benchmark::State& state) {
        benchmark_cpp_trade_collection(state, collect_strasser_trades);
    }
#endif

#if defined(CSV_BENCH_HAS_GLAZE)
    std::vector<csv_bench::Trade> collect_glaze_trades(const std::string& path) {
        const auto buffer = csv_bench::read_file_to_string(path);
        // Glaze's colwise layout reads a header followed by records for a vector of structs.
        constexpr glz::opts_csv options{.layout = glz::colwise, .use_headers = true};
        std::vector<csv_bench::Trade> trades;
        const auto error = glz::read<options>(trades, buffer);
        if (error) {
            throw std::runtime_error("Glaze could not collect trades from the input file: " +
                glz::format_error(error, buffer));
        }
        return trades;
    }

    void BM_glaze_collect_trade_8col(benchmark::State& state) {
        benchmark_cpp_trade_collection(state, collect_glaze_trades);
    }
#endif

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

#if defined(CSV_BENCH_HAS_ZSV)
    template<class Number>
    void parse_zsv_number(std::string_view field, Number& value) {
        const auto end = field.data() + field.size();
        const auto result = std::from_chars(field.data(), end, value);
        if (result.ec != std::errc{} || result.ptr != end) {
            throw std::runtime_error("Invalid numeric field in libzsv trade collection.");
        }
    }

    struct ZsvTrades {
        zsv_parser parser = nullptr;
        std::vector<csv_bench::Trade> trades;
        std::array<unsigned int, 3> columns{};
        std::exception_ptr error;
    };

    void zsv_trade_row(void* context) noexcept {
        auto& input = *static_cast<ZsvTrades*>(context);
        try {
            if (zsv_cell_count(input.parser) != 8) {
                throw std::runtime_error("Expected eight columns in libzsv trade row.");
            }
            csv_bench::Trade trade;
            trade.note.assign(csv_bench::zsv_cell_view(input.parser, input.columns[0]));
            parse_zsv_number(csv_bench::zsv_cell_view(input.parser, input.columns[1]), trade.quantity);
            parse_zsv_number(csv_bench::zsv_cell_view(input.parser, input.columns[2]), trade.amount);
            input.trades.push_back(std::move(trade));
        } catch (...) {
            input.error = std::current_exception();
            zsv_abort(input.parser);
        }
    }

    void zsv_trade_header(void* context) noexcept {
        auto& input = *static_cast<ZsvTrades*>(context);
        try {
            if (zsv_cell_count(input.parser) != 8) {
                throw std::runtime_error("Expected eight columns in libzsv trade header.");
            }
            constexpr std::array<std::string_view, 3> names{"note", "quantity", "amount"};
            input.columns.fill(8);
            for (unsigned int column = 0; column < 8; ++column) {
                const auto name = csv_bench::zsv_cell_view(input.parser, column);
                const auto match = std::find(names.begin(), names.end(), name);
                if (match != names.end()) {
                    auto& index = input.columns[match - names.begin()];
                    if (index != 8) {
                        throw std::runtime_error("Duplicate libzsv trade header: " + std::string(name));
                    }
                    index = column;
                }
            }
            if (std::find(input.columns.begin(), input.columns.end(), 8) != input.columns.end()) {
                throw std::runtime_error("Missing required libzsv trade headers.");
            }
            zsv_set_row_handler(input.parser, zsv_trade_row);
        } catch (...) {
            input.error = std::current_exception();
            zsv_abort(input.parser);
        }
    }

    std::vector<csv_bench::Trade> collect_zsv_trades(const std::string& path) {
        ZsvTrades input;
        csv_bench::read_zsv(path, input, zsv_trade_header);
        return std::move(input.trades);
    }

    void BM_zsv_collect_trade_8col(benchmark::State& state) {
        benchmark_cpp_trade_collection(state, collect_zsv_trades);
    }
#endif

    void collection_workers(benchmark::internal::Benchmark* bench) {
        bench->Arg(1);
#if CSV_ENABLE_THREADS
        bench->Arg(2)->Arg(4)->Arg(8)->Arg(12);
#endif
        bench->UseRealTime()->Unit(benchmark::kMillisecond);
    }

    BENCHMARK(BM_csv_parser_collect_trade_8col)->Apply(collection_workers);
    BENCHMARK(BM_csv_parser_collect_trade_chunk_8col)->Apply(collection_workers);
    BENCHMARK(BM_csv_parser_collect_trade_vector_8col)->Apply(collection_workers);
    BENCHMARK(BM_csv_parser_collect_csvrow_chunk_8col)->Apply(collection_workers);
    BENCHMARK(BM_csv_parser_collect_csvrow_vector_8col)->Apply(collection_workers);
    BENCHMARK(BM_csv_parser_collect_trade_chunk_guess_8col)->Apply(collection_workers);
    BENCHMARK(BM_csv_parser_collect_trade_vector_guess_8col)->Apply(collection_workers);
    BENCHMARK(BM_csv_parser_collect_csvrow_chunk_guess_8col)->Apply(collection_workers);
    BENCHMARK(BM_csv_parser_collect_csvrow_vector_guess_8col)->Apply(collection_workers);
#if defined(CSV_BENCH_HAS_RUST_CSV)
    BENCHMARK(BM_rust_csv_collect_trade_8col)->UseRealTime()->Unit(benchmark::kMillisecond);
#endif
#if defined(CSV_BENCH_HAS_STRASSER)
    BENCHMARK(BM_strasser_collect_trade_8col)->UseRealTime()->Unit(benchmark::kMillisecond);
#endif
#if defined(CSV_BENCH_HAS_GLAZE)
    BENCHMARK(BM_glaze_collect_trade_8col)->UseRealTime()->Unit(benchmark::kMillisecond);
#endif
#if defined(CSV_BENCH_HAS_ZSV)
    BENCHMARK(BM_zsv_collect_trade_8col)->UseRealTime()->Unit(benchmark::kMillisecond);
#endif

}

#if defined(CSV_BENCH_HAS_STRASSER) || defined(CSV_BENCH_HAS_GLAZE) || defined(CSV_BENCH_HAS_ZSV) || defined(CSV_BENCH_HAS_ARROW)
void csv_bench::verify_trade_peer(std::string_view engine, const std::string& path) {
    using TradeCollector = std::vector<Trade>(*)(const std::string&);
    TradeCollector collect = nullptr;
#ifdef CSV_BENCH_HAS_ARROW
    if (engine == "arrow1") collect = [](const std::string& p) { return arrow_trades(p, 1); };
    if (engine == "arrow4") collect = [](const std::string& p) { return arrow_trades(p, 4); };
    if (engine == "arrow12") collect = [](const std::string& p) { return arrow_trades(p, 12); };
#endif
#if defined(CSV_BENCH_HAS_STRASSER)
    if (engine == "strasser") {
        collect = collect_strasser_trades;
    }
#endif
#if defined(CSV_BENCH_HAS_GLAZE)
    if (engine == "glaze") {
        collect = collect_glaze_trades;
    }
#endif
#if defined(CSV_BENCH_HAS_ZSV)
    if (engine == "zsv") {
        collect = collect_zsv_trades;
    }
#endif
    if (!collect) {
        throw std::runtime_error("Trade verification engine was not built: " + std::string(engine));
    }

    const auto peer = collect(path);
    csv::CSVReader reader(path, csv_bench::trade_collection_format(1));
    csv_bench::check_workers(reader, 1);
    auto baseline = reader.rows<csv_bench::Trade>();
    const auto values_match = [](const csv_bench::Trade& lhs, const csv_bench::Trade& rhs) {
        return lhs.note == rhs.note && lhs.quantity == rhs.quantity && lhs.amount == rhs.amount &&
            std::bit_cast<std::uint64_t>(lhs.amount) == std::bit_cast<std::uint64_t>(rhs.amount);
    };
    if (!std::equal(baseline.begin(), baseline.end(), peer.begin(), peer.end(), values_match)) {
        throw std::runtime_error("Trade verification failed for " + std::string(engine));
    }
    const auto checksum = csv_bench::trade_checksum(peer);
    std::cout << "{\"rows\":" << peer.size() << ",\"checksum\":" << checksum << "}\n";
}
#endif
