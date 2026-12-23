// Compare both readers in one build with the same decoded profile loop.
#include "csv.hpp"
#include "analysis.hpp"
#include <chrono>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    const std::string mode(argv[1]);
    const size_t workers = std::stoul(argv[2]);
    csv::CSVFormat format;
    format.delimiter(',').header_row(0).variable_columns(csv::VariableColumnPolicy::THROW)
        .threading(workers > 1).speculative_parallel_threads(workers).speculative_parallel_min_bytes(0);
    csv_bench::Analysis result("profile");
    result.columns.resize(8);
    auto profile = [&](auto&& row) {
        csv_bench::Cell fields[8];
        size_t count = 0;
        for (auto text : row) {
            if (count == 8) throw std::runtime_error("Too many fields");
            fields[count++] = {text.data(), text.size()};
        }
        result.add(fields, count);
    };
    auto consume = [&](csv::CSVRowView row) { profile(row); };
    const auto start = std::chrono::steady_clock::now();
    csv::CSVError error;
    {
        auto reader = csv::CSVReader::try_open(argv[3], error, format);
        if (!reader || reader->parse_worker_count() != workers) return 1;
        if (mode == "reader") {
            csv::CSVRow row;
            while (reader->try_read_row(row, error)) profile(row.to_sv_range());
        } else if (mode == "callback") {
            error = reader->for_each_row(consume);
        } else if (mode == "bool") {
            error = reader->for_each_row([&](csv::CSVRowView row) {
                profile(row);
                return true;
            });
        } else if (mode == "error") {
            error = reader->for_each_row([&](csv::CSVRowView row) {
                profile(row);
                return csv::CSVError{};
            });
        } else if (mode == "stop100" || mode == "stop10000") {
            const size_t interval = mode == "stop100" ? 100 : 10000;
            size_t left;
            do {
                left = interval;
                error = reader->for_each_row([&](csv::CSVRowView row) {
                    profile(row);
                    return --left != 0;
                });
            } while (!error && !left);
        } else return 2;
        if (reader->n_rows() != result.rows) return 1;
        result.chunks = reader->speculative_diagnostics().chunks;
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    if (error) {
        std::cerr << error.context << '\n';
        return 1;
    }
    result.print(std::chrono::duration<double>(elapsed).count());
}
