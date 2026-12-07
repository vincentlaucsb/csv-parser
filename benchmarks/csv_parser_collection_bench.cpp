#include "trade_collection_bench_common.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <limits>
#include <locale>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
    using Clock = std::chrono::steady_clock;

    double elapsed_seconds(Clock::time_point start) {
        return std::chrono::duration<double>(Clock::now() - start).count();
    }

    void benchmark_id(const std::string& path, const csv::CSVFormat& format, std::size_t workers) {
        std::uint64_t rows = 0;
        std::uint64_t min_id = (std::numeric_limits<std::uint64_t>::max)();
        std::uint64_t max_id = 0;
        std::uint64_t sum = 0;
        std::size_t chunks = 0;

        const auto start = Clock::now();
        {
            csv::CSVReader reader(path, format);
            csv_bench::check_workers(reader, workers);
            std::uint64_t id = 0;
            auto binding = reader.bind_columns(csv::column("id", id));
            while (reader.read_row(binding)) {
                ++rows;
                min_id = (std::min)(min_id, id);
                max_id = (std::max)(max_id, id);
                sum += id;
                if (sum < id) {
                    throw std::runtime_error("The id sum exceeds uint64_t.");
                }
            }
            chunks = reader.speculative_diagnostics().chunks;
        }
        const auto seconds = elapsed_seconds(start);

        std::cout << "{\"seconds\":" << seconds << ",\"rows\":" << rows
                  << ",\"min\":" << (rows == 0 ? 0 : min_id) << ",\"max\":" << max_id
                  << ",\"sum\":" << sum << ",\"chunks\":" << chunks << "}\n";
    }

    void benchmark_collect(const std::string& path, const csv::CSVFormat& format,
                           std::size_t workers, bool read_chunks) {
        std::size_t chunks = 0;
        const auto collect = read_chunks ? csv_bench::collect_trades_in_chunks
                                         : csv_bench::collect_trades;
        const auto start = Clock::now();
        const auto trades = collect(path, format, workers, &chunks);
        const auto seconds = elapsed_seconds(start);

        std::cout << "{\"seconds\":" << seconds << ",\"rows\":" << trades.size()
                  << ",\"checksum\":" << csv_bench::trade_checksum(trades)
                  << ",\"chunks\":" << chunks << "}\n";
    }

    int usage() {
        std::cerr << "Usage: csv_parser_collection_bench id|collect|collect-chunk PATH WORKERS\n";
        return 2;
    }
}

int main(int argc, char** argv) {
    if (argc != 4) {
        return usage();
    }
    const std::string_view mode(argv[1]);
    const std::string_view worker_arg(argv[3]);
    std::size_t workers = 0;
    const auto parsed = std::from_chars(worker_arg.data(), worker_arg.data() + worker_arg.size(), workers);
    if ((mode != "id" && mode != "collect" && mode != "collect-chunk") || parsed.ec != std::errc{} ||
        parsed.ptr != worker_arg.data() + worker_arg.size() || workers == 0) {
        return usage();
    }

    try {
        const std::string path(argv[2]);
        const auto format = csv_bench::trade_collection_format(workers);
        std::cout.imbue(std::locale::classic());
        std::cout << std::setprecision(std::numeric_limits<double>::max_digits10);
        if (mode == "id") {
            benchmark_id(path, format, workers);
        } else {
            benchmark_collect(path, format, workers, mode == "collect-chunk");
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
