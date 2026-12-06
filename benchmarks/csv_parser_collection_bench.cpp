#include <csv.hpp>

#include <algorithm>
#include <bit>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <locale>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
    struct Trade {
        std::string note;
        int quantity = 0;
        double amount = 0;
    };
}

template<>
struct csv::record_traits<Trade> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("note", &Trade::note),
             csv::column("quantity", &Trade::quantity),
             csv::column("amount", &Trade::amount));
    }
};

namespace {
    using Clock = std::chrono::steady_clock;

    double elapsed_seconds(Clock::time_point start) {
        return std::chrono::duration<double>(Clock::now() - start).count();
    }

    csv::CSVFormat benchmark_format(std::size_t workers) {
        csv::CSVFormat format;
        format.delimiter(',').header_row(0)
            .variable_columns(csv::VariableColumnPolicy::THROW)
            .threading(workers > 1)
            .speculative_parallel_threads(workers)
            .speculative_parallel_min_bytes(0);
        return format;
    }

    void check_workers(const csv::CSVReader& reader, std::size_t workers) {
        if (reader.parse_worker_count() != workers) {
            throw std::runtime_error("CSV reader did not activate the requested worker count.");
        }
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
            check_workers(reader, workers);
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

    class Fnv1a {
    public:
        void add_byte(unsigned char byte) {
            value_ ^= byte;
            value_ *= 1099511628211ULL;
        }

        void add_u64(std::uint64_t value) {
            for (int shift = 0; shift < 64; shift += 8) {
                add_byte(static_cast<unsigned char>(value >> shift));
            }
        }

        std::uint64_t value() const { return value_; }

    private:
        std::uint64_t value_ = 14695981039346656037ULL;
    };

    std::uint64_t checksum(const std::vector<Trade>& trades) {
        static_assert(std::numeric_limits<double>::is_iec559);
        Fnv1a hash;
        for (const auto& trade : trades) {
            hash.add_u64(trade.note.size());
            for (unsigned char byte : trade.note) {
                hash.add_byte(byte);
            }
            hash.add_u64(static_cast<std::uint64_t>(trade.quantity));
            hash.add_u64(std::bit_cast<std::uint64_t>(trade.amount));
        }
        return hash.value();
    }

    void benchmark_collect(const std::string& path, const csv::CSVFormat& format, std::size_t workers) {
        std::vector<Trade> trades;
        std::size_t chunks = 0;
        const auto start = Clock::now();
        {
            csv::CSVReader reader(path, format);
            check_workers(reader, workers);
            auto rows = reader.rows<Trade>();
            trades = std::vector<Trade>(
                std::make_move_iterator(rows.begin()), std::make_move_iterator(rows.end()));
            chunks = reader.speculative_diagnostics().chunks;
        }
        const auto seconds = elapsed_seconds(start);

        std::cout << "{\"seconds\":" << seconds << ",\"rows\":" << trades.size()
                  << ",\"checksum\":" << checksum(trades) << ",\"chunks\":" << chunks << "}\n";
    }

    int usage() {
        std::cerr << "Usage: csv_parser_collection_bench id|collect PATH WORKERS\n";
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
    if ((mode != "id" && mode != "collect") || parsed.ec != std::errc{} ||
        parsed.ptr != worker_arg.data() + worker_arg.size() || workers == 0) {
        return usage();
    }

    try {
        const std::string path(argv[2]);
        const auto format = benchmark_format(workers);
        std::cout.imbue(std::locale::classic());
        std::cout << std::setprecision(std::numeric_limits<double>::max_digits10);
        if (mode == "id") {
            benchmark_id(path, format, workers);
        } else {
            benchmark_collect(path, format, workers);
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
