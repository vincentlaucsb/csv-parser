#include "analysis.hpp"
#include "comparison_commands.hpp"
#ifdef CSV_BENCH_HAS_ARROW
#include "arrow_reader.hpp"
#endif

#include <csv.hpp>

#include <chrono>
#include <exception>
#include <filesystem>
#include <stdexcept>

#ifdef CSV_BENCH_HAS_GLAZE
#include "glaze_csv_bench_common.hpp"
#endif
#ifdef CSV_BENCH_HAS_RAPIDCSV
#include "rapidcsv_bench_common.hpp"
#endif
#ifdef CSV_BENCH_HAS_ZSV
#include "zsv_bench_common.hpp"
#endif
#ifdef CSV_BENCH_HAS_STRASSER
#include <csv.h>
#endif

namespace csv_bench {
namespace {
    Cell span(std::string_view text) { return {text.data(), text.size()}; }

    // Readers that expose an indexed row can share the same projection.
    struct Projection {
        Analysis& result;
        std::vector<Cell> fields;
        std::size_t width = 0, first = 0, second = 0;

        explicit Projection(Analysis& analysis) : result(analysis) {}

        template<class Get>
        void header(std::size_t count, Get get) {
            if (!count) throw std::runtime_error("Empty header");
            width = count;
            if (!result.first) {
                result.columns.resize(width);
                fields.resize(width);
                return;
            }
            first = second = width;
            for (std::size_t i = 0; i < width; ++i) {
                const std::string_view name = get(i);
                if (name == result.first) first = i;
                if (name == result.second) second = i;
            }
            if (first == width || second == width) throw std::runtime_error("Missing frequency column");
        }

        template<class Get>
        void row(std::size_t count, Get get) {
            if (count != width) throw std::runtime_error("Record width changed");
            if (result.first) {
                const Cell pair[]{span(get(first)), span(get(second))};
                result.add(pair, 2);
            } else {
                for (std::size_t i = 0; i < count; ++i) fields[i] = span(get(i));
                result.add(fields.data(), count);
            }
        }
    };

    void read_cpp(const std::string& path, Analysis& result, std::size_t workers, bool callback = false) {
        csv::CSVFormat format;
        format.delimiter(',').header_row(0).variable_columns(csv::VariableColumnPolicy::THROW)
            .threading(workers > 1).speculative_parallel_threads(workers).speculative_parallel_min_bytes(0);
        if (callback) {
            if (result.first) throw std::invalid_argument("Callback benchmark requires profile");
            std::vector<Cell> fields;
            const auto error = csv::for_each_row(path, format, [&](csv::CSVRowView row) {
                if (fields.empty()) {
                    result.columns.resize(row.size());
                    fields.resize(row.size());
                }
                if (row.size() != fields.size()) throw std::runtime_error("Record width changed");
                for (std::size_t i = 0; i < fields.size(); ++i) fields[i] = span(row[i]);
                result.add(fields.data(), fields.size());
            });
            if (error) throw std::runtime_error("CSV callback failed");
            return;
        }
        csv::CSVReader reader(path, format);
        if (reader.parse_worker_count() != workers) throw std::runtime_error("Unexpected worker count");
        if (result.first) {
            csv::string_view a, b;
            auto binding = reader.bind_columns(csv::column(result.first, a), csv::column(result.second, b));
            while (reader.read_row(binding)) {
                const Cell pair[]{span(a), span(b)};
                result.add(pair, 2);
            }
        } else {
            const auto width = reader.get_col_names().size();
            result.columns.resize(width);
            std::vector<Cell> fields(width);
            csv::CSVRow row;
            while (reader.read_row(row)) {
                if (row.size() != width) throw std::runtime_error("Record width changed");
                std::size_t i = 0;
                for (const auto field : row.to_sv_range()) fields[i++] = span(field);
                result.add(fields.data(), i);
            }
        }
        result.chunks = reader.speculative_diagnostics().chunks;
    }

#ifdef CSV_BENCH_HAS_RUST_CSV
    extern "C" bool rust_csv_analyze(const char*, const char*, const char*, void*,
                                     bool (*)(void*, const Cell*, std::size_t));

    struct RustInput {
        Analysis& result;
        std::exception_ptr error;
    };

    extern "C" bool visit_rust(void* context, const Cell* fields, std::size_t count) noexcept {
        auto& input = *static_cast<RustInput*>(context);
        try {
            if (fields) input.result.add(fields, count);
            else if (!input.result.first) input.result.columns.resize(count);
            return true;
        } catch (...) {
            input.error = std::current_exception();
            return false;
        }
    }

    void read_rust(const std::string& path, Analysis& result) {
        RustInput input{result, {}};
        const auto utf8 = std::filesystem::path(path).u8string();
        if (!rust_csv_analyze(reinterpret_cast<const char*>(utf8.c_str()), result.first,
                              result.second, &input, visit_rust)) {
            if (input.error) std::rethrow_exception(input.error);
            throw std::runtime_error("rust-csv failed to read input");
        }
    }
#endif

#ifdef CSV_BENCH_HAS_RAPIDCSV
    void read_rapid(const std::string& path, Analysis& result) {
        const rapidcsv::Document doc(path, rapidcsv::LabelParams(0, -1),
            rapidcsv::SeparatorParams(',', false, rapidcsv::sPlatformHasCR, true));
        Projection input(result);
        const auto names = doc.GetColumnNames();
        input.header(names.size(), [&](auto i) -> std::string_view { return names[i]; });
        const auto rows = doc.GetRowCount();
        for (std::size_t r = 0; r < rows; ++r)
            input.row(names.size(), [&](auto i) { return doc.GetCell<RapidcsvFieldView>(i, r).text; });
    }
#endif

#ifdef CSV_BENCH_HAS_GLAZE
    struct GlazeRows {
        using value_type = std::vector<std::string>;
        Projection input;
        const value_type* begin() const { return nullptr; }
        const value_type* end() const { return nullptr; }
        void push_back(const value_type& row) {
            auto get = [&](auto i) -> std::string_view { return row[i]; };
            if (!input.width) input.header(row.size(), get);
            else input.row(row.size(), get);
        }
    };

    void read_glaze(const std::string& path, Analysis& result) {
        const auto bytes = read_file_to_string(path);
        GlazeRows sink{Projection(result)};
        constexpr glz::opts_csv options{.layout = glz::rowwise, .use_headers = false};
        if (const auto error = glz::read<options>(sink, bytes))
            throw std::runtime_error(glz::format_error(error, bytes));
    }
#endif

#ifdef CSV_BENCH_HAS_STRASSER
    void read_strasser(const std::string& path, Analysis& result) {
        if (!result.first) throw std::invalid_argument("fast-cpp-csv-parser needs a fixed projection");
        io::CSVReader<2, io::trim_chars<>, io::double_quote_escape<',', '"'>> reader(path);
        reader.read_header(io::ignore_extra_column, result.first, result.second);
        char *a = nullptr, *b = nullptr;
        while (reader.read_row(a, b)) {
            const Cell pair[]{span(a), span(b)};
            result.add(pair, 2);
        }
    }
#endif

#ifdef CSV_BENCH_HAS_ZSV
    struct ZsvRows {
        Projection input;
        zsv_parser parser = nullptr;
        std::exception_ptr error;
    };

    void zsv_row(void* context) noexcept {
        auto& rows = *static_cast<ZsvRows*>(context);
        try {
            auto get = [&](auto i) { return zsv_cell_view(rows.parser, i); };
            const auto width = zsv_cell_count(rows.parser);
            if (!rows.input.width) rows.input.header(width, get);
            else rows.input.row(width, get);
        } catch (...) {
            rows.error = std::current_exception();
            zsv_abort(rows.parser);
        }
    }

    void read_libzsv(const std::string& path, Analysis& result) {
        ZsvRows rows{Projection(result), nullptr, {}};
        read_zsv(path, rows, zsv_row);
    }
#endif
}

void benchmark_analysis(std::string_view engine, std::string_view workload, const std::string& path) {
    Analysis result(workload);
    const auto start = std::chrono::steady_clock::now();
    if (engine == "cpp1") read_cpp(path, result, 1);
    else if (engine == "callback1") read_cpp(path, result, 1, true);
#if CSV_ENABLE_THREADS
    else if (engine == "callback4") read_cpp(path, result, 4, true);
    else if (engine == "callback12") read_cpp(path, result, 12, true);
#endif
#ifdef CSV_BENCH_HAS_ARROW
    else if (engine == "arrow1") arrow_analysis(path, result, 1);
    else if (engine == "arrow4") arrow_analysis(path, result, 4);
    else if (engine == "arrow12") arrow_analysis(path, result, 12);
#endif
#if CSV_ENABLE_THREADS
    else if (engine == "cpp4") read_cpp(path, result, 4);
    else if (engine == "cpp12") read_cpp(path, result, 12);
#endif
#ifdef CSV_BENCH_HAS_RUST_CSV
    else if (engine == "rust") read_rust(path, result);
#endif
#ifdef CSV_BENCH_HAS_STRASSER
    else if (engine == "strasser") read_strasser(path, result);
#endif
#ifdef CSV_BENCH_HAS_GLAZE
    else if (engine == "glaze") read_glaze(path, result);
#endif
#ifdef CSV_BENCH_HAS_RAPIDCSV
    else if (engine == "rapidcsv") read_rapid(path, result);
#endif
#ifdef CSV_BENCH_HAS_ZSV
    else if (engine == "zsv") read_libzsv(path, result);
#endif
    else throw std::invalid_argument("Unknown or disabled analysis reader");
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
    result.print(elapsed.count());
}
}
