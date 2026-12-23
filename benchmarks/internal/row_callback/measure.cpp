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
    if (mode == "callback") {
        error = csv::for_each_row(argv[3], format, consume);
    } else {
        auto reader = csv::CSVReader::try_open(argv[3], error, format);
        if (!reader || reader->parse_worker_count() != workers) return 1;
        if (mode == "reader") {
            csv::CSVRow row;
            while (reader->try_read_row(row, error)) profile(row.to_sv_range());
        } else if (mode == "probe") {
            // Diagnostic run only. Observe the same visitor's actual chunks.
            error = csv::internals::RowVisitor<decltype(consume)>(*reader, consume).run();
        } else return 2;
        result.chunks = reader->speculative_diagnostics().chunks;
    }
    const auto elapsed = std::chrono::steady_clock::now() - start;
    if (error) {
        std::cerr << error.context << '\n';
        return 1;
    }
    result.print(std::chrono::duration<double>(elapsed).count());
}
