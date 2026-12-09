#include "bench_common.hpp"
#include "field_checksum.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>

#if defined(CSV_BENCH_HAS_GLAZE)
#include "glaze_csv_bench_common.hpp"
#endif

#if defined(CSV_BENCH_HAS_RAPIDCSV)
#include "rapidcsv_bench_common.hpp"
#endif

#if defined(CSV_BENCH_HAS_STRASSER)
#include <csv.h>
#endif

#if defined(CSV_BENCH_HAS_RUST_CSV)
extern "C" bool rust_csv_checksum_all(const char* utf8_path, std::uint64_t* rows, std::uint64_t* checksum);
#endif

namespace {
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

    BENCHMARK(BM_strasser_checksum_all_8col)->UseRealTime()->Unit(benchmark::kMillisecond);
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

    BENCHMARK(BM_rust_csv_checksum_all_8col)->UseRealTime()->Unit(benchmark::kMillisecond);
#endif

#if defined(CSV_BENCH_HAS_GLAZE)
    class GlazeChecksumRows {
    public:
        using value_type = std::array<std::string, 8>;

        // Glaze accepts an input range of rows and appends each completed row.
        // The range stays empty because the sink consumes rows during insertion.
        const value_type* begin() const { return nullptr; }
        const value_type* end() const { return nullptr; }

        void push_back(const value_type& row) {
            if (!has_header_) {
                has_header_ = true;
                return;
            }
            for (const auto& field : row) {
                checksum_.add_field(field);
            }
            ++rows_;
        }

        csv_bench::ChecksumResult result() const {
            return {rows_, checksum_.value()};
        }

    private:
        csv_bench::Fnv64 checksum_;
        std::uint64_t rows_ = 0;
        bool has_header_ = false;
    };

    csv_bench::ChecksumResult checksum_glaze(const std::string& path) {
        const auto buffer = csv_bench::read_file_to_string(path);
        GlazeChecksumRows sink;
        constexpr glz::opts_csv options{.layout = glz::rowwise, .use_headers = false};
        if (const auto error = glz::read<options>(sink, buffer)) {
            throw std::runtime_error(glz::format_error(error, buffer));
        }
        return sink.result();
    }

    void BM_glaze_checksum_all_8col(benchmark::State& state) {
        csv_bench::benchmark_checksum(state, checksum_glaze);
    }

    BENCHMARK(BM_glaze_checksum_all_8col)->UseRealTime()->Unit(benchmark::kMillisecond);
#endif

#if defined(CSV_BENCH_HAS_RAPIDCSV)
    csv_bench::ChecksumResult checksum_rapidcsv(const std::string& path) {
        const rapidcsv::Document document(path, rapidcsv::LabelParams(0, -1),
            rapidcsv::SeparatorParams(',', false, rapidcsv::sPlatformHasCR, true));
        csv_bench::Fnv64 checksum;
        const auto rows = document.GetRowCount();
        for (std::size_t row = 0; row < rows; ++row) {
            for (std::size_t column = 0; column < 8; ++column) {
                checksum.add_field(document.GetCell<csv_bench::RapidcsvFieldView>(column, row).text);
            }
        }
        return {rows, checksum.value()};
    }

    void BM_rapidcsv_checksum_all_8col(benchmark::State& state) {
        csv_bench::benchmark_checksum(state, checksum_rapidcsv);
    }

    BENCHMARK(BM_rapidcsv_checksum_all_8col)->UseRealTime()->Unit(benchmark::kMillisecond);
#endif
}
