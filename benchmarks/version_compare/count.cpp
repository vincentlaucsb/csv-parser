#include <csv.hpp>

#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
struct Counts {
    std::uint64_t rows = 0;
    std::uint64_t fields = 0;
    std::size_t workers = 0;
    std::size_t speculative_chunks = 0;
};

Counts count(const std::string& path, const csv::CSVFormat& format) {
    Counts counts;
    csv::CSVReader reader(path, format);
    csv::CSVRow row;
    while (reader.read_row(row)) {
        ++counts.rows;
        counts.fields += row.size();
    }
    counts.workers = reader.parse_worker_count();
    counts.speculative_chunks = reader.speculative_diagnostics().chunks;
    return counts;
}
}

int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "usage: csv_version_count FILE WORKERS\n";
        return 2;
    }
    try {
        const std::string path = argv[1];
        const std::string workers_arg = argv[2];
        std::size_t parsed = 0;
        const auto workers = std::stoull(workers_arg, &parsed);
        if (workers_arg.find_first_not_of("0123456789") != std::string::npos ||
            parsed != workers_arg.size() || workers == 0 ||
            static_cast<std::size_t>(workers) != workers) {
            throw std::invalid_argument("WORKERS must be a positive worker count");
        }
        csv::CSVFormat format;
        format.delimiter(',').header_row(0)
            .variable_columns(csv::VariableColumnPolicy::THROW)
            .threading(workers > 1)
            .speculative_parallel_threads(static_cast<std::size_t>(workers))
            .speculative_parallel_min_bytes(0);

        const auto start = std::chrono::steady_clock::now();
        const auto counts = count(path, format);
        const std::chrono::duration<double, std::milli> elapsed =
            std::chrono::steady_clock::now() - start;
        std::cout << std::setprecision(12)
                  << "{\"ms\":" << elapsed.count() << ",\"rows\":" << counts.rows
                  << ",\"fields\":" << counts.fields << ",\"workers\":" << counts.workers
                  << ",\"speculative_chunks\":" << counts.speculative_chunks << "}\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
