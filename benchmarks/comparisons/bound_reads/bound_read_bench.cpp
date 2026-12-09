#include "bench_common.hpp"
#include <csv.hpp>
#include <csv.h>

#include <filesystem>

namespace {
    template<class T>
    struct Column {
        const char* name;
        T value{};
        size_t position = 0;
    };

    using Text = Column<std::string>;
    using Integer = Column<int>;
    using Number = Column<double>;

    size_t checksum(const std::string& text) {
        return text.size() + (text.empty() ? 0 : static_cast<unsigned char>(text.front()));
    }

    double checksum(double number) { return number; }

    struct Result {
        size_t rows = 0;
        double sum = 0;

        template<class... Columns>
        void observe(const Columns&... columns) {
            sum += (checksum(columns.value) + ...);
            ++rows;
        }
    };

    enum class Reader { positional, bound, strasser };

    size_t column_position(const csv::CSVReader& reader, const char* name) {
        const auto position = reader.index_of(name);
        if (position < 0) throw std::runtime_error(std::string("Missing benchmark column: ") + name);
        return static_cast<size_t>(position);
    }

    template<Reader Mode, class... Columns>
    Result read(const std::string& path, Columns&... columns) {
        Result result;
        if constexpr (Mode == Reader::strasser) {
            io::CSVReader<sizeof...(Columns), io::trim_chars<>, io::double_quote_escape<',', '"'>> reader(path);
            reader.read_header(io::ignore_extra_column, columns.name...);
            while (reader.read_row(columns.value...)) result.observe(columns...);
        } else {
            csv::CSVFormat format;
            format.delimiter(',').header_row(0).threading(false);
            csv::CSVReader reader(path, format);
            if constexpr (Mode == Reader::bound) {
                auto binding = reader.bind_columns(csv::column(columns.name, columns.value)...);
                while (reader.read_row(binding)) result.observe(columns...);
            } else {
                ((columns.position = column_position(reader, columns.name)), ...);
                csv::CSVRow row;
                while (reader.read_row(row)) {
                    if (!(row[columns.position].try_get(columns.value) && ...))
                        throw std::runtime_error("Positional read failed.");
                    result.observe(columns...);
                }
            }
        }
        return result;
    }

    template<Reader Mode, class... Columns>
    void measure(benchmark::State& state, Columns... columns) {
        const auto& path = csv_bench::input_path();
        const auto bytes = std::filesystem::file_size(path);
        Result result;
        for (auto _ : state) {
            result = read<Mode>(path, columns...);
            benchmark::DoNotOptimize(result.sum);
        }
        csv_bench::set_items_processed(state, result.rows);
        csv_bench::set_bytes_processed(state, bytes);
        state.counters["rows"] = static_cast<double>(result.rows);
        state.counters["checksum"] = result.sum;
    }

    template<Reader Mode> void selected_city(benchmark::State& state) {
        measure<Mode>(state, Text{"city"}, Integer{"quantity"}, Number{"amount"});
    }

    template<Reader Mode> void selected_note(benchmark::State& state) {
        measure<Mode>(state, Text{"note"}, Integer{"quantity"}, Number{"amount"});
    }

    template<Reader Mode> void all_columns(benchmark::State& state) {
        measure<Mode>(state, Integer{"id"}, Text{"city"}, Text{"state"}, Text{"category"},
            Number{"amount"}, Integer{"quantity"}, Text{"flag"}, Text{"note"});
    }

#define CSV_REGISTER_READERS(workload) \
BENCHMARK(workload<Reader::positional>)->UseRealTime(); \
BENCHMARK(workload<Reader::bound>)->UseRealTime(); \
BENCHMARK(workload<Reader::strasser>)->UseRealTime()

    CSV_REGISTER_READERS(selected_city);
    CSV_REGISTER_READERS(selected_note);
    CSV_REGISTER_READERS(all_columns);
#undef CSV_REGISTER_READERS
}

CSV_BENCHMARK_MAIN()
