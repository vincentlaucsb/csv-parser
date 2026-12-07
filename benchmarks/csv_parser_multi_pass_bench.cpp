#include "bench_common.hpp"
#include "trade_collection_bench_common.hpp"

#include <csv.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_map>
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
// The C headers use the C99 restrict keyword.
#define restrict
extern "C" {
#include <zsv.h>
}
#undef restrict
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

    template<class Collect>
    void benchmark_cpp_trade_collection(benchmark::State& state, Collect collect) {
        benchmark_trade_collection(state, [&](const std::string& path, std::size_t& rows) {
            auto trades = collect(path);
            rows = trades.size();
            return trades;
        });
    }

    void BM_csv_parser_collect_trade_8col(benchmark::State& state) {
        const auto workers = static_cast<std::size_t>(state.range(0));
        const auto format = csv_bench::trade_collection_format(workers);

        benchmark_cpp_trade_collection(state, [&](const std::string& path) {
            return csv_bench::collect_trades(path, format, workers);
        });
    }

    void BM_csv_parser_collect_trade_chunk_8col(benchmark::State& state) {
        const auto workers = static_cast<std::size_t>(state.range(0));
        const auto format = csv_bench::trade_collection_format(workers);

        benchmark_cpp_trade_collection(state, [&](const std::string& path) {
            return csv_bench::collect_trades_in_chunks(path, format, workers);
        });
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
    std::string_view zsv_cell_view(zsv_parser parser, unsigned int index) {
        const auto cell = zsv_get_cell(parser, index);
        return {reinterpret_cast<const char*>(cell.str), cell.len};
    }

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
            trade.note.assign(zsv_cell_view(input.parser, input.columns[0]));
            parse_zsv_number(zsv_cell_view(input.parser, input.columns[1]), trade.quantity);
            parse_zsv_number(zsv_cell_view(input.parser, input.columns[2]), trade.amount);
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
                const auto name = zsv_cell_view(input.parser, column);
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
        std::FILE* stream = nullptr;
#if defined(_MSC_VER)
        fopen_s(&stream, path.c_str(), "rb");
#else
        stream = std::fopen(path.c_str(), "rb");
#endif
        std::unique_ptr<std::FILE, decltype(&std::fclose)> file(stream, std::fclose);
        if (!file) {
            throw std::runtime_error("Could not open libzsv input: " + path);
        }

        ZsvTrades input;
        zsv_opts options{};
        // libzsv v1.4.4 keeps ZSV_MODE_COMPAT private. Force it even in a
        // build that defaults to the fast engine.
        constexpr unsigned char zsv_compat_engine = 255;
        options.scan_engine = zsv_compat_engine;
        options.stream = file.get();
        // Keep FILE I/O in this executable when libzsv is supplied by a DLL.
        options.read = [](void* buffer, size_t size, size_t count, void* stream) {
            return std::fread(buffer, size, count, static_cast<std::FILE*>(stream));
        };
        options.ctx = &input;
        options.row_handler = zsv_trade_header;
        std::unique_ptr<zsv_scanner, decltype(&zsv_delete)> parser(zsv_new(&options), zsv_delete);
        if (!parser) {
            throw std::runtime_error("Could not initialize libzsv.");
        }
        input.parser = parser.get();
        zsv_status status;
        while ((status = zsv_parse_more(input.parser)) == zsv_status_ok) {
        }
        if (status == zsv_status_no_more_input && !std::ferror(file.get())) {
            status = zsv_finish(input.parser);
        }
        if (input.error) {
            std::rethrow_exception(input.error);
        }
        if (status != zsv_status_ok) {
            throw std::runtime_error("libzsv could not parse trades: " + std::to_string(status));
        }
        return std::move(input.trades);
    }

    void BM_zsv_collect_trade_8col(benchmark::State& state) {
        benchmark_cpp_trade_collection(state, collect_zsv_trades);
    }
#endif

    BENCHMARK(BM_csv_parser_materialize_csvrow_8col)->UseRealTime()->Unit(benchmark::kMillisecond);
    BENCHMARK(BM_csv_parser_multi_pass_csvrow_8col)->UseRealTime()->Unit(benchmark::kMillisecond);
    BENCHMARK(BM_csv_parser_materialize_and_multi_pass_csvrow_8col)->UseRealTime()->Unit(benchmark::kMillisecond);
    BENCHMARK(BM_csv_parser_collect_trade_8col)
        ->Arg(1)
#if CSV_ENABLE_THREADS
        ->Arg(4)->Arg(8)->Arg(12)
#endif
        ->UseRealTime()->Unit(benchmark::kMillisecond);
    BENCHMARK(BM_csv_parser_collect_trade_chunk_8col)
        ->Arg(1)
#if CSV_ENABLE_THREADS
        ->Arg(4)->Arg(8)->Arg(12)
#endif
        ->UseRealTime()->Unit(benchmark::kMillisecond);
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

#if defined(CSV_BENCH_HAS_STRASSER) || defined(CSV_BENCH_HAS_GLAZE) || defined(CSV_BENCH_HAS_ZSV)
    using TradeCollector = std::vector<csv_bench::Trade>(*)(const std::string&);

    void verify_trade_peer(std::string_view engine, const std::string& path) {
        TradeCollector collect = nullptr;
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
}

int main(int argc, char** argv) {
    try {
#if defined(CSV_BENCH_HAS_STRASSER) || defined(CSV_BENCH_HAS_GLAZE) || defined(CSV_BENCH_HAS_ZSV)
        if (argc == 4 && std::string_view(argv[1]) == "--verify-trade-peer") {
            verify_trade_peer(argv[2], argv[3]);
            return 0;
        }
#endif
        return csv_bench::benchmark_main(argc, argv);
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
