#include "bench_common.hpp"
#include "field_checksum.hpp"
#include "trade_collection_bench_common.hpp"

#include <array>
#include <tuple>

#if defined(CSV_BENCH_HAS_STRASSER)
#include <csv.h>
#endif

#if defined(CSV_BENCH_HAS_RUST_CSV)
extern "C" bool rust_csv_checksum_all(const char* utf8_path, std::uint64_t* rows, std::uint64_t* checksum);
#endif

namespace {
    void BM_csv_parser_checksum_all_8col(benchmark::State& state) {
        const auto workers = static_cast<std::size_t>(state.range(0));
        const auto format = csv_bench::trade_collection_format(workers);
        csv_bench::benchmark_checksum(state, [&](const std::string& path) {
            csv::CSVReader reader(path, format);
            csv_bench::check_workers(reader, workers);
            if (reader.get_col_names().size() != 8) {
                throw std::runtime_error("CSV checksum input must have an eight-column header.");
            }

            csv_bench::Fnv64 hash;
            std::uint64_t rows = 0;
            csv::CSVRow row;
            while (reader.read_row(row)) {
                for (auto field : row.to_sv_range()) {
                    hash.add_field(field);
                }
                ++rows;
            }
            return csv_bench::ChecksumResult{rows, hash.value()};
        });
    }

#if defined(CSV_BENCH_HAS_STRASSER)
    csv_bench::ChecksumResult checksum_strasser(const std::string& path) {
        io::CSVReader<8, io::trim_chars<>, io::double_quote_escape<',', '"'>> reader(path);
        std::array<const char*, 8> fields;
        const auto read = [&] {
            return std::apply([&](auto&... field) { return reader.read_row(field...); }, fields);
        };
        if (!read()) {
            throw std::runtime_error("CSV checksum input must have an eight-column header.");
        }

        csv_bench::Fnv64 hash;
        std::uint64_t rows = 0;
        while (read()) {
            for (const auto* field : fields) {
                hash.add_field(field);
            }
            ++rows;
        }
        return {rows, hash.value()};
    }

    void BM_strasser_checksum_all_8col(benchmark::State& state) {
        csv_bench::benchmark_checksum(state, checksum_strasser);
    }
#endif

#if defined(CSV_BENCH_HAS_RUST_CSV)
    void BM_rust_csv_checksum_all_8col(benchmark::State& state) {
        const auto utf8_path = std::filesystem::path(csv_bench::input_path()).u8string();
        csv_bench::benchmark_checksum(state, [&](const std::string&) {
            csv_bench::ChecksumResult result{};
            if (!rust_csv_checksum_all(reinterpret_cast<const char*>(utf8_path.c_str()), &result.rows,
                                       &result.checksum)) {
                throw std::runtime_error("Rust CSV could not checksum the input file.");
            }
            return result;
        });
    }
#endif

    BENCHMARK(BM_csv_parser_checksum_all_8col)->Arg(1)
#if CSV_ENABLE_THREADS
        ->Arg(4)->Arg(12)
#endif
        ->UseRealTime()->Unit(benchmark::kMillisecond);
#if defined(CSV_BENCH_HAS_STRASSER)
    BENCHMARK(BM_strasser_checksum_all_8col)->UseRealTime()->Unit(benchmark::kMillisecond);
#endif
#if defined(CSV_BENCH_HAS_RUST_CSV)
    BENCHMARK(BM_rust_csv_checksum_all_8col)->UseRealTime()->Unit(benchmark::kMillisecond);
#endif
}
