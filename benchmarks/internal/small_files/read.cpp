#include "small_file_record.hpp"

#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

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

template<class Consume>
auto read_file(const std::string& path, const csv::CSVFormat& format, bool stream, Consume consume_rows) {
    if (stream) {
        std::ifstream source(path, std::ios::binary);
        csv::CSVReader reader(source, format);
        return consume_rows(reader);
    }
    csv::CSVReader reader(path, format);
    return consume_rows(reader);
}

using Clock = std::chrono::steady_clock;

using Time = std::chrono::time_point<std::chrono::system_clock, std::chrono::milliseconds>;

struct Mixed {
    int id;
    unsigned units;
    float rate;
    double price;
    long double total;
    bool active;
    Time at;
    std::chrono::hours day;
    std::string note;
    int balance;
};

template<>
struct csv::record_traits<Mixed> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("id", &Mixed::id), csv::column("units", &Mixed::units),
            csv::column("rate", &Mixed::rate), csv::column("price", &Mixed::price),
            csv::column("total", &Mixed::total), csv::column("active", &Mixed::active),
            csv::column("at", &Mixed::at), csv::column("day", &Mixed::day),
            csv::column("note", &Mixed::note), csv::column("balance", &Mixed::balance));
    }
};

void verify(const Record& row, int i, Counts* counts) {
    const int expected = 3 * i - 2;
    if (row.c0 != expected || row.c1 != expected + 1 || row.c2 != expected + 2)
        throw std::runtime_error("Unexpected value in typed vector");
    if (counts) {
        counts->add(std::to_string(row.c0));
        counts->add(std::to_string(row.c1));
        counts->add(std::to_string(row.c2));
    }
}

void verify(const Mixed& row, int i, Counts* counts) {
    if (row.id != i || row.units != unsigned(i + 10) || row.rate != i + 0.25f ||
        row.price != -i - 0.125 || row.total != i * 100.0L || row.active != (i % 2 == 1) ||
        row.at.time_since_epoch().count() != 1000 * (i % 60) + 123 || row.day.count() != 24 * (i % 28) ||
        row.note != "row" + std::to_string(i) || row.balance != -i)
        throw std::runtime_error("Unexpected mixed record");
    if (counts) {
        const auto digits = [](int n) { return std::to_string(100 + n).substr(1); };
        counts->add(std::to_string(row.id));
        counts->add(std::to_string(row.units));
        counts->add(std::to_string(i) + ".25");
        counts->add("-" + std::to_string(i) + ".125");
        counts->add(std::to_string(i) + "e2");
        counts->add(row.active ? "true" : "false");
        counts->add("1970-01-01T00:00:" + digits(i % 60) + ".123Z");
        counts->add("1970-01-" + digits(i % 28 + 1));
        counts->add(row.note);
        counts->add(std::to_string(row.balance));
    }
}

template<class Row, size_t Width>
void measure_vector(const std::string& path, const csv::CSVFormat& format, bool stream, size_t repeats) {
    Counts counts;
    auto collect = [&](csv::CSVReader& reader) {
        std::vector<Row> rows(reader);
        if (!repeats) {
            counts.workers = reader.parse_worker_count();
            counts.chunks = reader.speculative_diagnostics().chunks;
        }
        return rows;
    };

    Clock::duration elapsed{};
    for (size_t i = 0; i < (repeats ? repeats : 1); ++i) {
        const auto start = Clock::now();
        const auto rows = read_file(path, format, stream, collect);
        elapsed += Clock::now() - start;
        int index = 0;
        for (const auto& row : rows) verify(row, ++index, repeats ? nullptr : &counts);
        counts.rows += rows.size();
    }
    if (repeats)
        std::cout << std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count() << ' ';
    std::cout << counts.rows << ' ' << counts.rows * Width;
    if (!repeats)
        std::cout << ' ' << counts.hash << ' ' << counts.workers << ' ' << counts.chunks;
    std::cout << std::endl;
}

int main() {
    std::string path, mode, input, dialect;
    size_t repeats;
    while (std::cin >> path >> input >> dialect >> mode >> repeats) {
        auto format = dialect == "guess" ? csv::CSVFormat::guess_csv() : csv::CSVFormat();
        if (dialect == "known") format.delimiter(',').header_row(0);
        if (mode == "sync") format.threading(false);
        if (mode == "four" || mode == "four_large") {
            format.speculative_parallel_threads(4).speculative_parallel_min_bytes(0);
            if (mode == "four") format.chunk_size(512000);
        }
        const bool stream = input == "stream";
        if (input == "vector" || input == "vector_stream") {
            measure_vector<Record, 3>(path, format, input == "vector_stream", repeats);
            continue;
        }
        if (input == "mixed" || input == "mixed_stream") {
            measure_vector<Mixed, 10>(path, format, input == "mixed_stream", repeats);
            continue;
        }
        const bool bound = mode == "bound";
        if (!repeats) {
            const auto c = read_file(path, format, stream,
                [bound](csv::CSVReader& reader) { return consume<true>(reader, bound); });
            std::cout << c.rows << ' ' << c.fields << ' ' << c.hash << ' '
                      << c.workers << ' ' << c.chunks << std::endl;
            continue;
        }
        size_t rows = 0, fields = 0;
        const auto start = Clock::now();
        for (size_t i = 0; i < repeats; ++i) {
            const auto c = read_file(path, format, stream,
                [bound](csv::CSVReader& reader) { return consume<false>(reader, bound); });
            rows += c.rows;
            fields += c.fields;
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start);
        std::cout << elapsed.count() << ' ' << rows << ' ' << fields << std::endl;
    }
}
