#include "glaze_csv_bench_common.hpp"

#include <csv.h>
#include <csv.hpp>

#include <array>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

struct Record {
    int c0, c1, c2;
};

template<>
struct csv::record_traits<Record> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("c0", &Record::c0), csv::column("c1", &Record::c1), csv::column("c2", &Record::c2));
    }
};

namespace {
    using Rows = std::vector<Record>;

    Rows collect_csv(const std::string& path) {
        csv::CSVReader reader(path, csv::CSVFormat().delimiter(',').header_row(0));
        return Rows(reader);
    }

    Rows collect_strasser(const std::string& path) {
        io::CSVReader<3, io::trim_chars<>, io::double_quote_escape<',', '"'>> reader(path);
        reader.read_header(io::ignore_no_column, "c0", "c1", "c2");
        Rows rows;
        Record row{};
        while (reader.read_row(row.c0, row.c1, row.c2)) rows.push_back(row);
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

    long long measure(Reader reader, const std::string& path, int reads) {
        using Clock = std::chrono::steady_clock;
        Clock::duration elapsed{};
        for (int i = 0; i < reads; ++i) {
            const auto start = Clock::now();
            const auto rows = reader.collect(path);
            elapsed += Clock::now() - start;
            if (rows.size() != 100) throw std::runtime_error("Expected 100 records");
            int expected = 1;
            for (const auto& row : rows) {
                if (row.c0 != expected || row.c1 != expected + 1 || row.c2 != expected + 2)
                    throw std::runtime_error(std::string(reader.name) + " returned incorrect values");
                expected += 3;
            }
        }
        return std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count();
    }
}

int main(int argc, char** argv) try {
    if (argc != 2) throw std::runtime_error("Expected the path to 100x3.csv");
    const std::string path = argv[1];
    constexpr std::array readers{Reader{"csv_parser", collect_csv}, Reader{"strasser", collect_strasser},
                                 Reader{"glaze", collect_glaze}};
    for (auto reader : readers) measure(reader, path, 20);
    // Rotate the starting reader in both directions, covering all six orders.
    constexpr int reads = 250;
    std::cout << "round,reader,reads,ns\n";
    for (int round = 0; round < 24; ++round) {
        for (int i = 0; i < 3; ++i) {
            const auto reader = readers[(round + (round % 6 < 3 ? i : 3 - i)) % 3];
            const auto ns = measure(reader, path, reads);
            std::cout << round << ',' << reader.name << ',' << reads << ',' << ns << '\n';
        }
    }
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
