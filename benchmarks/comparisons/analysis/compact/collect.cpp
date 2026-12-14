// Build against each revision's library. Verify retained fields after stopping the timer.
#define CLASSIFY_SCALAR_FLOAT_BACKEND_HEADER "csv_fast_float_backend.hpp"
#include "trade_collection_bench_common.hpp"
#include <array>
#include <chrono>
#include <iomanip>
#include <iostream>

namespace {
    using Clock = std::chrono::steady_clock;
    using Vector = std::vector<csv::CSVRow>;

    struct Pass {
        uint64_t bytes = 0, empty = 0;
        double seconds = 0;

        void add(csv::string_view field) {
            bytes += field.size();
            empty += field.empty();
        }
    };

    template<bool Single>
    Pass traverse(const Vector& rows) {
        Pass result;
        for (const auto& row : rows) {
            if constexpr (Single) {
                result.add(row[1].get_sv());
            } else {
                for (size_t i = 0; i < row.size(); ++i)
                    result.add(row[i].get_sv());
            }
        }
        return result;
    }

    void measure_access(const Vector& rows, bool single) {
        // A volatile indirect call per pass keeps repeated reads opaque to the
        // optimizer without adding a barrier or a volatile write per field.
        auto volatile scan = single ? &traverse<true> : &traverse<false>;
        std::array<Pass, 5> passes{};
        const size_t count = single ? 1 : passes.size();
        for (size_t i = 0; i < count; ++i) {
            const auto start = Clock::now();
            passes[i] = scan(rows);
            passes[i].seconds = std::chrono::duration<double>(Clock::now() - start).count();
        }
        std::cout << ",\"passes\":[";
        for (size_t i = 0; i < count; ++i) {
            const auto& p = passes[i];
            if (i) std::cout << ',';
            std::cout << '[' << p.seconds << ',' << p.bytes << ',' << p.empty << ']';
        }
        std::cout << ']';
    }

    template<class Rows>
    void measure(const std::string& path, size_t workers, std::string_view task) {
        const auto format = csv_bench::trade_collection_format(workers);
        size_t chunks = 0;
        const auto start = Clock::now();
        auto rows = [&]() {
            csv::CSVReader reader(path, format);
            csv_bench::check_workers(reader, workers);
            Rows result(reader);
            chunks = reader.speculative_diagnostics().chunks;
            return result;
        }();
        const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
        std::cout << std::setprecision(16) << "{\"seconds\":" << seconds
                  << ",\"chunks\":" << chunks << ",\"rows\":" << rows.size();
        if constexpr (std::is_same_v<Rows, Vector>) {
            if (task == "single" || task == "all") {
                measure_access(rows, task == "single");
                std::cout << "}\n";
                return;
            }
        }
        csv_bench::Fnv64 hash;
        for (const auto& row : rows) {
            if (row.size() != 8) throw std::runtime_error("Wrong width");
            for (auto field : row.to_sv_range()) hash.add_field(field);
        }
        std::cout << ",\"checksum\":" << hash.value() << "}\n";
    }
}

int main(int argc, char** argv) {
    if (argc != 4) return 2;
    const auto workers = std::stoul(argv[3]);
    const std::string_view task(argv[1]);
    if (task == "vector" || task == "single" || task == "all")
        measure<Vector>(argv[2], workers, task);
    else if (task == "frame")
        measure<csv::DataFrame<>>(argv[2], workers, task);
    else return 2;
}
