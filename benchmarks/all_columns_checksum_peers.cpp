#include "bench_common.hpp"
#include "field_checksum.hpp"

#if defined(CSV_BENCH_HAS_GLAZE)
#include "glaze_csv_bench_common.hpp"

#include <array>
#endif

#if defined(CSV_BENCH_HAS_RAPIDCSV)
#include <rapidcsv.h>
#endif

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

#if defined(CSV_BENCH_HAS_RAPIDCSV)
namespace {
    struct RapidcsvFieldView {
        std::string_view text;
    };
}

namespace rapidcsv {
    // GetCell's custom converter can borrow the decoded field directly.
    template<>
    void Converter<RapidcsvFieldView>::ToVal(const std::string& field, RapidcsvFieldView& view) const {
        view.text = field;
    }
}
#endif

namespace {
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
                checksum.add_field(document.GetCell<RapidcsvFieldView>(column, row).text);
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
