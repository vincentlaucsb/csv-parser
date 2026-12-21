#include "glaze_csv_bench_common.hpp"

#include <csv.h>
#include "mixed_record.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {
    using Rows = std::vector<Mixed>;

    // Both peers use the same ISO parser as csv-parser. Glaze provides
    // a cursor and fast-cpp-csv-parser provides a terminated field.
    template<class T>
    bool read_time(const char*& pos, const char* end, T& value) {
        std::uint64_t ms;
        if (!classify_scalar::parse_timestamp_prefix(pos, end, ms)) return false;
        const auto elapsed = std::chrono::milliseconds(ms);
        if constexpr (std::is_same_v<T, Time>) value = Time(elapsed);
        else value = std::chrono::duration_cast<T>(elapsed);
        return true;
    }

    template<class T>
    void read_time(std::string_view field, T& value) {
        auto pos = field.data();
        const auto end = pos + field.size();
        if (!read_time(pos, end, value) || pos != end)
            throw std::runtime_error("Invalid ISO date or timestamp");
    }

    struct GlazeTime {
        template<auto Opts>
        static void op(auto& value, auto& ctx, auto& it, auto end) {
            const char* pos = it;
            if (!read_time(pos, end, value)) ctx.error = glz::error_code::parse_number_failure;
            else it += pos - it;
        }
    };
}

// Glaze 7.5 parses float and double. The exponent values in this
// fixture are exact in double, as they are in the shared record.
template<>
struct glz::from<glz::CSV, long double> {
    template<auto Opts>
    static void op(long double& value, auto& ctx, auto& it, auto end) {
        double parsed{};
        glz::from<glz::CSV, double>::template op<Opts>(parsed, ctx, it, end);
        value = parsed;
    }
};

template<> struct glz::from<glz::CSV, Time> : GlazeTime {};
template<> struct glz::from<glz::CSV, std::chrono::hours> : GlazeTime {};

namespace {

    Rows collect_csv(const std::string& path) {
        csv::CSVReader reader(path, csv::CSVFormat().delimiter(',').header_row(0));
        return Rows(reader);
    }

    Rows collect_strasser(const std::string& path) {
        io::CSVReader<10, io::trim_chars<>, io::double_quote_escape<',', '"'>> reader(path);
        reader.read_header(io::ignore_no_column, "id", "units", "rate", "price", "total", "active",
            "at", "day", "note", "balance");
        Rows rows;
        Mixed row{};
        const char *active, *at, *day;
        while (reader.read_row(row.id, row.units, row.rate, row.price, row.total, active,
                               at, day, row.note, row.balance)) {
            const char* end = active + std::char_traits<char>::length(active);
            if (!classify_scalar::parse_bool_prefix(active, end, row.active) || active != end)
                throw std::runtime_error("Invalid boolean");
            read_time(at, row.at);
            read_time(day, row.day);
            rows.push_back(row);
        }
        return rows;
    }

    Rows collect_glaze(const std::string& path) {
        const auto buffer = csv_bench::read_file_to_string(path);
        constexpr glz::opts_csv options{.layout = glz::colwise, .use_headers = true};
        Rows rows;
        if (auto error = glz::read<options>(rows, buffer)) {
            throw std::runtime_error(glz::format_error(error, buffer));
        }
        return rows;
    }

    struct Reader {
        const char* name;
        Rows (*collect)(const std::string&);
    };

    struct Input {
        std::string path;
        size_t rows;
    };

    struct Measurement {
        long long ns;
        int rounded_prices;
    };

    Measurement measure(Reader reader, const Input& input, int reads) {
        using Clock = std::chrono::steady_clock;
        Clock::duration elapsed{};
        int rounded = 0;
        for (int i = 0; i < reads; ++i) {
            const auto start = Clock::now();
            const auto rows = reader.collect(input.path);
            elapsed += Clock::now() - start;
            if (rows.size() != input.rows) throw std::runtime_error("Unexpected mixed record count");
            int index = 0;
            // fast-cpp-csv-parser accumulates digits separately. Prices
            // such as -4.125 can differ by one representable double.
            for (const auto& row : rows) {
                if (!verify_mixed(row, ++index, reader.collect == collect_strasser)) ++rounded;
            }
        }
        return {std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count(), rounded};
    }
}

int main(int argc, char** argv) try {
    if (argc != 3) throw std::runtime_error("Expected paths to mixed30.csv and mixed1177.csv");
    const std::array inputs{Input{argv[1], 30}, Input{argv[2], 1177}};
    constexpr std::array readers{Reader{"csv_parser", collect_csv}, Reader{"strasser", collect_strasser},
                                 Reader{"glaze", collect_glaze}};
    for (const auto& input : inputs)
        for (auto reader : readers) measure(reader, input, 20);

    constexpr int reads = 250;
    std::cout << "round,rows,reader,reads,ns,rounded_prices\n";
    for (int round = 0; round < 24; ++round) {
        // Each of the six reader orders runs twice with each file first.
        for (int file = 0; file < 2; ++file) {
            const auto& input = inputs[(round / 6 + file) % 2];
            for (int i = 0; i < 3; ++i) {
                const auto reader = readers[(round + (round % 6 < 3 ? i : 3 - i)) % 3];
                const auto [ns, rounded] = measure(reader, input, reads);
                std::cout << round << ',' << input.rows << ',' << reader.name << ',' << reads
                          << ',' << ns << ',' << rounded << '\n';
            }
        }
    }
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
