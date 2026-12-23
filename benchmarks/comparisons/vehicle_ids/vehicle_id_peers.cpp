#include "bench_common.hpp"
#include "comparison_commands.hpp"
#ifdef CSV_BENCH_HAS_ARROW
#include "arrow_reader.hpp"
#endif
#include "id_aggregation.hpp"

#include <chrono>
#include <iomanip>
#include <locale>
#include <string>

#if defined(CSV_BENCH_HAS_GLAZE)
#if defined(_WIN32) && !defined(NOMINMAX)
#define NOMINMAX
#endif
#include <external/mio.hpp>
#include <glaze/csv.hpp>

#include <array>

namespace csv_bench {
    struct GlazeCell {
        std::string_view raw;

        std::string_view text() const {
            if (raw.size() >= 2 && raw.front() == '"' && raw.back() == '"') {
                return raw.substr(1, raw.size() - 2);
            }
            return raw;
        }
    };
}

template<>
struct glz::from<glz::CSV, csv_bench::GlazeCell> {
    template<auto Options>
    static void op(csv_bench::GlazeCell& cell, glz::is_context auto&& context, auto&& it, auto end) {
        const auto first = it;
        // Let Glaze scan skipped fields, including doubled quotes and embedded line breaks.
        glz::skip_value<glz::CSV>::op<Options>(context, it, end);
        cell.raw = {first, static_cast<std::size_t>(it - first)};
    }
};
#endif

#if defined(CSV_BENCH_HAS_RAPIDCSV)
#include "rapidcsv_bench_common.hpp"
#endif

#if defined(CSV_BENCH_HAS_ZSV)
#include "zsv_bench_common.hpp"
#endif

#if defined(CSV_BENCH_HAS_STRASSER)
#include <csv.h>
#endif

namespace {
    using csv_bench::IdAggregation;
    using IdReader = IdAggregation (*)(const std::string&);

#if defined(CSV_BENCH_HAS_GLAZE)
    class GlazeIdRow {
    public:
        using value_type = csv_bench::GlazeCell;

        const value_type* begin() const { return cells_.data(); }
        const value_type* end() const { return cells_.data() + width_; }

        void push_back(value_type cell) {
            if (width_ == cells_.size()) {
                throw std::runtime_error("Glaze vehicle input exceeds 26 columns.");
            }
            cells_[width_++] = cell;
        }

    private:
        std::array<value_type, 26> cells_{};
        std::size_t width_ = 0;
    };

    class GlazeIdRows {
    public:
        using value_type = GlazeIdRow;

        const value_type* begin() const { return nullptr; }
        const value_type* end() const { return nullptr; }

        void push_back(const GlazeIdRow& row) {
            if (!header_width_) {
                const auto id = std::find_if(row.begin(), row.end(), [](const auto& cell) {
                    return cell.text() == "id";
                });
                if (id == row.end()) {
                    throw std::runtime_error("Missing id header in Glaze input.");
                }
                header_width_ = row.end() - row.begin();
                column_ = id - row.begin();
                return;
            }
            if (row.end() - row.begin() != header_width_) {
                throw std::runtime_error("Unexpected column count in Glaze input.");
            }
            result_.add(row.begin()[column_].text());
        }

        IdAggregation result() const {
            if (!header_width_) {
                throw std::runtime_error("Missing header in Glaze input.");
            }
            return result_;
        }

    private:
        std::ptrdiff_t header_width_ = 0;
        std::ptrdiff_t column_ = 0;
        IdAggregation result_;
    };

    IdAggregation aggregate_glaze_id(const std::string& path) {
        std::error_code map_error;
        const auto mapping = mio::make_mmap_source(path, map_error);
        if (map_error) {
            throw std::system_error(map_error, "Could not map Glaze input");
        }
        const std::string_view buffer(mapping.data(), mapping.size());
        GlazeIdRows rows;
        constexpr glz::opts_csv options{.layout = glz::rowwise, .use_headers = false};
        if (const auto error = glz::read<options>(rows, buffer)) {
            throw std::runtime_error(glz::format_error(error, buffer));
        }
        return rows.result();
    }
#endif

#if defined(CSV_BENCH_HAS_RAPIDCSV)
    IdAggregation aggregate_rapidcsv_id(const std::string& path) {
        const rapidcsv::Document document(path, rapidcsv::LabelParams(0, -1),
            rapidcsv::SeparatorParams(',', false, rapidcsv::sPlatformHasCR, true));
        const auto column = document.GetColumnIdx("id");
        if (column < 0) {
            throw std::runtime_error("Missing id header in rapidcsv input.");
        }

        const auto rows = document.GetRowCount();
        IdAggregation result;
        for (std::size_t row = 0; row < rows; ++row) {
            result.add(document.GetCell<csv_bench::RapidcsvFieldView>(column, row).text);
        }
        return result;
    }
#endif

#if defined(CSV_BENCH_HAS_ZSV)
    struct ZsvIds {
        zsv_parser parser = nullptr;
        IdAggregation result;
        std::exception_ptr error;
        std::size_t width = 0;
        std::size_t column = 0;
    };

    void zsv_id_row(void* context) noexcept {
        auto& input = *static_cast<ZsvIds*>(context);
        try {
            if (zsv_cell_count(input.parser) != input.width) {
                throw std::runtime_error("Unexpected column count in libzsv input.");
            }
            input.result.add(csv_bench::zsv_cell_view(input.parser, input.column));
        } catch (...) {
            input.error = std::current_exception();
            zsv_abort(input.parser);
        }
    }

    void zsv_id_header(void* context) noexcept {
        auto& input = *static_cast<ZsvIds*>(context);
        try {
            input.width = zsv_cell_count(input.parser);
            for (std::size_t column = 0; column < input.width; ++column) {
                if (csv_bench::zsv_cell_view(input.parser, column) == "id") {
                    input.column = column;
                    zsv_set_row_handler(input.parser, zsv_id_row);
                    return;
                }
            }
            throw std::runtime_error("Missing id header in libzsv input.");
        } catch (...) {
            input.error = std::current_exception();
            zsv_abort(input.parser);
        }
    }

    IdAggregation aggregate_zsv_id(const std::string& path) {
        ZsvIds input;
        csv_bench::read_zsv(path, input, zsv_id_header);
        if (!input.width) {
            throw std::runtime_error("Missing header in libzsv input.");
        }
        return input.result;
    }
#endif

#if defined(CSV_BENCH_HAS_STRASSER)
    IdAggregation aggregate_strasser_id(const std::string& path) {
        io::CSVReader<1, io::trim_chars<>, io::double_quote_escape<',', '"'>> reader(path);
        reader.read_header(io::ignore_extra_column, "id");
        IdAggregation result;
        std::uint64_t id = 0;
        while (reader.read_row(id)) {
            result.add(id);
        }
        return result;
    }
#endif

#if defined(CSV_BENCH_HAS_GLAZE) || defined(CSV_BENCH_HAS_RAPIDCSV) || defined(CSV_BENCH_HAS_ZSV) || defined(CSV_BENCH_HAS_STRASSER)
    void benchmark_id(benchmark::State& state, IdReader read) {
        const auto& path = csv_bench::input_path();
        const auto bytes = std::filesystem::file_size(path);
        IdAggregation result;
        for (auto _ : state) {
            result = read(path);
            benchmark::DoNotOptimize(result);
        }
        state.counters["rows"] = static_cast<double>(result.rows);
        csv_bench::set_items_processed(state, result.rows);
        csv_bench::set_bytes_processed(state, bytes);
    }
#endif

#if defined(CSV_BENCH_HAS_GLAZE)
    BENCHMARK_CAPTURE(benchmark_id, glaze_vehicle_id, aggregate_glaze_id)
        ->UseRealTime()->Unit(benchmark::kMillisecond);
#endif
#if defined(CSV_BENCH_HAS_RAPIDCSV)
    BENCHMARK_CAPTURE(benchmark_id, rapidcsv_vehicle_id, aggregate_rapidcsv_id)
        ->UseRealTime()->Unit(benchmark::kMillisecond);
#endif
#if defined(CSV_BENCH_HAS_ZSV)
    BENCHMARK_CAPTURE(benchmark_id, zsv_vehicle_id, aggregate_zsv_id)
        ->UseRealTime()->Unit(benchmark::kMillisecond);
#endif
#if defined(CSV_BENCH_HAS_STRASSER)
    BENCHMARK_CAPTURE(benchmark_id, strasser_vehicle_id, aggregate_strasser_id)
        ->UseRealTime()->Unit(benchmark::kMillisecond);
#endif

    IdReader get_reader(std::string_view engine) {
#ifdef CSV_BENCH_HAS_ARROW
        if (engine == "arrow1") return [](const std::string& p) { return csv_bench::arrow_ids(p, 1); };
        if (engine == "arrow4") return [](const std::string& p) { return csv_bench::arrow_ids(p, 4); };
        if (engine == "arrow12") return [](const std::string& p) { return csv_bench::arrow_ids(p, 12); };
#endif
#if defined(CSV_BENCH_HAS_GLAZE)
        if (engine == "glaze") {
            return aggregate_glaze_id;
        }
#endif
#if defined(CSV_BENCH_HAS_RAPIDCSV)
        if (engine == "rapidcsv") {
            return aggregate_rapidcsv_id;
        }
#endif
#if defined(CSV_BENCH_HAS_ZSV)
        if (engine == "zsv") {
            return aggregate_zsv_id;
        }
#endif
#if defined(CSV_BENCH_HAS_STRASSER)
        if (engine == "strasser") {
            return aggregate_strasser_id;
        }
#endif
        throw std::runtime_error("Vehicle id benchmark engine was not built: " + std::string(engine));
    }
}

void csv_bench::benchmark_vehicle_id(std::string_view engine, const std::string& path) {
    const auto read = get_reader(engine);
    const auto start = std::chrono::steady_clock::now();
    const auto result = read(path);
    const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

    std::cout.imbue(std::locale::classic());
    std::cout << std::setprecision(std::numeric_limits<double>::max_digits10);
    print_id_aggregation(seconds, result);
}
