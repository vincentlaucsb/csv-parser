#include <csv.hpp>
#include <internal/parser/bound_row.hpp>
#include <chrono>
#include <iostream>
#include <fstream>

using namespace csv;
using Clock = std::chrono::steady_clock;

struct Item {
    int id;
    std::string text;
};

struct Count {
    size_t rows = 0, fields = 0, end = 0;
};

int main(int argc, char** argv) {
    if (argc != 6) return 2;
    const std::string path = argv[1], mode = argv[2];
    const auto workers = std::stoul(argv[3]), expected = std::stoul(argv[4]);
    const char delimiter = argv[5][0];
    std::ifstream file(path, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(file)), {});
    CSVFormat format;
    format.delimiter(delimiter).header_row(0).threading(workers > 1)
        .speculative_parallel_threads(workers).speculative_parallel_min_bytes(0);
    Count count;
    size_t chunks = 0;
    uint64_t hash = 0;
    auto add = [&](size_t value) { hash = hash * 131 + value; };
    auto check = [&](int id, csv::string_view text) {
        add(id);
        for (unsigned char byte : text) add(byte);
        ++count.rows;
    };
    std::vector<Item> collected;
    Clock::time_point start, stop;
    if (mode == "chunk" || mode == "one" || mode == "batch") {
        using namespace csv::internals;
        using namespace csv::internals::parser;
        BoundScanner scanner(make_parse_flags(delimiter, '"'), WhitespaceMap{});
        const std::vector<size_t> columns;
        BoundRowSink sink{columns, nullptr, nullptr, nullptr, &count, [](void*) {},
            [](void*, size_t, csv::string_view) {},
            [](void* context, size_t width, csv::string_view raw, size_t offset) {
                auto& result = *static_cast<Count*>(context);
                ++result.rows;
                result.fields += width;
                result.end = offset + raw.size();
            }};
        size_t used = 0;
        start = Clock::now();
        if (mode == "chunk") {
            used = scanner.parse_chunk(bytes, {}, sink).complete_prefix_length;
            scanner.end_feed();
        } else if (mode == "one") {
            used = scanner.parse_prefix(bytes, {}, sink, {}, 1, true).complete_prefix_length;
            while (used < bytes.size()) {
                auto step = scanner.resume_prefix(sink, true).complete_prefix_length;
                if (!step) return 3;
                used += step;
            }
        } else {
            while (used < bytes.size()) {
                auto step = scanner.parse_prefix(csv::string_view(bytes).substr(used), {}, sink,
                    ParserChunkOptions({}, used), 256, true).complete_prefix_length;
                if (!step) return 3;
                used += step;
            }
        }
        stop = Clock::now();
        if (count.end != bytes.size() || count.rows != expected + 1 ||
            count.fields != count.rows * 3 || (mode != "chunk" && used != bytes.size())) return 4;
    } else {
        start = Clock::now();
        {
            CSVReader reader(path, format);
            auto visit = [&](CSVRowView row) {
                add(row.byte_offset());
                add(row.size());
                ++count.rows;
            };
            if (mode == "callback") {
                if (reader.for_each_row(visit)) return 5;
            } else if (mode == "stop") {
                if (reader.for_each_row([&](CSVRowView row) { visit(row); return true; })) return 5;
            } else if (mode == "rows") {
                CSVRow row;
                while (reader.read_row(row)) {
                    add(row.byte_offset());
                    add(row.size());
                    ++count.rows;
                }
            } else {
                Item item{};
                int number = 0, value = 0;
                csv::string_view view;
                if (mode == "numeric") {
                    auto binding = reader.bind_columns(item.id, number, value);
                    while (reader.read_row(binding)) {
                        add(item.id);
                        add(number);
                        add(value);
                        ++count.rows;
                    }
                } else if (mode == "dense") {
                    auto binding = reader.bind_columns(item.id, number, item.text);
                    while (reader.read_row(binding)) check(item.id, item.text);
                } else if (mode == "view") {
                    auto binding = reader.bind_columns(column(0, item.id), column(2, view));
                    while (reader.read_row(binding)) check(item.id, view);
                } else {
                    auto binding = reader.bind_columns(column(0, item.id), column(2, item.text));
                    while (reader.read_row(binding)) {
                        if (mode == "vector") collected.push_back(item);
                        else check(item.id, item.text);
                    }
                }
            }
            chunks = reader.speculative_diagnostics().chunks;
        }
        stop = Clock::now();
        for (const auto& item : collected) check(item.id, item.text);
        if (count.rows != expected || (workers > 1 && expected >= 500000 && !chunks)) return 6;
    }
    std::cout << std::chrono::duration_cast<std::chrono::nanoseconds>(stop - start).count()
              << ' ' << count.rows << ' ' << count.fields << ' ' << hash << ' ' << chunks << '\n';
}
