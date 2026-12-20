#include "csv.hpp"

#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>

struct Counts {
    size_t rows = 0, fields = 0, workers = 0, chunks = 0;
    uint64_t hash = 14695981039346656037ULL;
    void add(csv::string_view field) {
        for (unsigned char c : field)
            hash = (hash ^ c) * 1099511628211ULL;
        hash = (hash ^ 255) * 1099511628211ULL;
    }
};

template<bool Verify>
Counts consume(csv::CSVReader& reader, bool bound) {
    Counts result;
    if (bound) {
        csv::string_view a, b, c;
        auto binding = reader.bind_columns(a, b, c);
        while (reader.read_row(binding)) {
            ++result.rows;
            result.fields += 3;
            if constexpr (Verify) {
                result.add(a);
                result.add(b);
                result.add(c);
            }
        }
    }
    else {
        csv::CSVRow row;
        while (reader.read_row(row)) {
            ++result.rows;
            result.fields += row.size();
            if constexpr (Verify)
                for (auto field : row) result.add(field.get<csv::string_view>());
        }
    }
    if constexpr (Verify) {
        result.workers = reader.parse_worker_count();
        result.chunks = reader.speculative_diagnostics().chunks;
    }
    return result;
}

template<bool Verify>
Counts read_file(const std::string& path, const csv::CSVFormat& format, bool stream, bool bound) {
    if (stream) {
        std::ifstream source(path, std::ios::binary);
        csv::CSVReader reader(source, format);
        return consume<Verify>(reader, bound);
    }
    csv::CSVReader reader(path, format);
    return consume<Verify>(reader, bound);
}

int main() {
    std::string path, mode, input, dialect;
    size_t repeats;
    while (std::cin >> path >> input >> dialect >> mode >> repeats) {
        auto format = dialect == "guess" ? csv::CSVFormat::guess_csv() : csv::CSVFormat();
        if (dialect == "known") format.delimiter(',').header_row(0);
        if (mode == "sync") format.threading(false);
        if (mode == "four")
            format.speculative_parallel_threads(4).speculative_parallel_min_bytes(0).chunk_size(512000);
        const bool stream = input == "stream";
        const bool bound = mode == "bound";
        if (!repeats) {
            const auto c = read_file<true>(path, format, stream, bound);
            std::cout << c.rows << ' ' << c.fields << ' ' << c.hash << ' '
                      << c.workers << ' ' << c.chunks << std::endl;
            continue;
        }
        size_t rows = 0, fields = 0;
        using Clock = std::chrono::steady_clock;
        const auto start = Clock::now();
        for (size_t i = 0; i < repeats; ++i) {
            const auto c = read_file<false>(path, format, stream, bound);
            rows += c.rows;
            fields += c.fields;
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start);
        std::cout << elapsed.count() << ' ' << rows << ' ' << fields << std::endl;
    }
}
