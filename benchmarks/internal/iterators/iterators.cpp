#include "csv.hpp"
#include "field_checksum.hpp"

#include <chrono>
#include <fstream>
#include <iostream>
#include <ranges>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
    using Clock = std::chrono::steady_clock;
    using Rows = std::vector<csv::CSVRow>;
    constexpr size_t row_count = 500001;
    constexpr size_t field_count = row_count * 8;

    struct Digest {
        csv_bench::Fnv64 hash;
        size_t count = 0;

        void add(csv::string_view text) {
            hash.add_field(text);
            ++count;
        }
    };

    template<class Work>
    std::uint64_t measure(const std::string& name, size_t count, Work work) {
        Digest digest;
        const auto start = Clock::now();
        work(digest);
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start);
        if (digest.count != count) throw std::runtime_error("Wrong count in " + name);
        std::cout << name << ',' << ns.count() << ',' << digest.hash.value() << '\n';
        return digest.hash.value();
    }

    void verify(std::uint64_t actual, std::uint64_t expected) {
        if (actual != expected) throw std::runtime_error("Field checksum mismatch");
    }

    csv::CSVFormat format(size_t workers) {
        csv::CSVFormat options;
        options.delimiter(',').quote('"').header_row(0).chunk_size(10000000)
            .threading(workers > 1).speculative_parallel_min_bytes(1)
            .speculative_parallel_threads(workers);
        return options;
    }

    void fields(const csv::CSVRow& row, Digest& digest) {
        for (const auto& field : row) digest.add(field.get_sv());
    }

    void indexed(const csv::CSVRow& row, Digest& digest) {
        for (size_t i = 0; i < row.size(); ++i) digest.add(row[i].get_sv());
    }

    std::uint64_t retained(const Rows& rows) {
        auto scan = [&](const char* name, auto visit) {
            return measure(name, field_count, [&](Digest& digest) {
                for (const auto& row : rows) visit(row, digest);
            });
        };
        const auto expected = scan("indexed", indexed);
        verify(scan("forward", fields), expected);
        verify(scan("subscript", [](const auto& row, Digest& digest) {
            auto first = row.begin();
            for (size_t i = 0; i < row.size(); ++i) digest.add(first[i].get_sv());
        }), expected);
        verify(scan("strings", [](const auto& row, Digest& digest) {
            for (const auto& text : static_cast<std::vector<std::string>>(row)) digest.add(text);
        }), expected);
        const auto reverse = scan("reverse", [](const auto& row, Digest& digest) {
            for (auto it = row.rbegin(), end = row.rend(); it != end; ++it) digest.add(it->get_sv());
        });
        verify(scan("standard_reverse", [](const auto& row, Digest& digest) {
            for (const auto& field : row | std::views::reverse) digest.add(field.get_sv());
        }), reverse);
        return expected;
    }

    void read(const char* path, size_t workers, bool stream, std::uint64_t expected) {
        const auto options = format(workers);
        const auto suffix = std::string(stream ? "_stream_" : "_mmap_") + std::to_string(workers);
        auto scan = [&](const char* name, auto visit) {
            size_t chunks = 0;
            const auto result = measure(name + suffix, field_count, [&](Digest& digest) {
                auto consume = [&](csv::CSVReader& reader) {
                    for (const auto& row : reader) visit(row, digest);
                    chunks = reader.speculative_diagnostics().chunks;
                };
                if (stream) {
                    std::ifstream file(path, std::ios::binary);
                    csv::CSVReader reader(file, options);
                    consume(reader);
                } else {
                    csv::CSVReader reader(path, options);
                    consume(reader);
                }
            });
            verify(result, expected);
            if ((workers > 1) != (chunks > 0)) throw std::runtime_error("Unexpected speculative mode");
        };
        scan("fields", fields);
        scan("indexed", indexed);
    }

    void columns(csv::DataFrame<>& frame, const std::string& state) {
        const auto column = frame.column_view("name");
        auto scan = [&](const char* name, auto visit) {
            return measure(state + name, 4 * row_count, [&](Digest& digest) {
                for (int pass = 0; pass < 4; ++pass) visit(digest);
            });
        };
        const auto expected = scan("_views", [&](Digest& digest) {
            for (size_t i = 0; i < row_count; ++i) digest.add(column.get_sv(i));
        });
        verify(scan("_cells", [&](Digest& digest) {
            for (const auto& cell : column) digest.add(cell.get_sv());
        }), expected);
        verify(scan("_postfix", [&](Digest& digest) {
            for (auto it = column.begin(), end = column.end(); it != end; it++) digest.add(it->get_sv());
        }), expected);
    }
}

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    csv::CSVReader reader(argv[1], format(1));
    auto rows = static_cast<Rows>(reader);
    if (rows.size() != row_count) throw std::runtime_error("Unexpected row count");
    const auto expected = retained(rows);

    csv::DataFrame<> frame(std::move(rows));
    columns(frame, "clean");
    const std::string edit = "edited_value_longer_than_small_string_capacity_1234";
    for (size_t i = 0; i < row_count; i += 499) frame.at(i)["name"] = csv::string_view(edit);
    columns(frame, "sparse");
    frame.column_view("id").erase();
    columns(frame, "mapped");
    for (size_t i = 0; i < row_count; i += 5) frame.at(i)["name"] = csv::string_view(edit);
    columns(frame, "edited");

    for (bool stream : {false, true}) {
        read(argv[1], 1, stream, expected);
#if CSV_ENABLE_THREADS
        read(argv[1], 4, stream, expected);
#endif
    }
}
