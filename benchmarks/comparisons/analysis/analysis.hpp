#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace csv_bench {
    // Byte spans are valid through the call to add(). Match CsvField in the Rust adapter.
    struct Cell {
        const char* data;
        std::size_t size;
        std::string_view text() const { return size ? std::string_view(data, size) : std::string_view{}; }
    };

    struct ColumnStats {
        std::uint64_t empty = 0;
        std::uint64_t longest = 0;
        std::uint64_t bytes = 0;
    };

    struct Analysis {
        explicit Analysis(std::string_view workload);
        void add(const Cell* fields, std::size_t count);
        void print(double seconds) const;

        const char* first = nullptr;
        const char* second = nullptr;
        bool numeric = false;
        std::uint64_t rows = 0;
        std::uint64_t longest = 0;
        std::size_t chunks = 0;
        std::vector<ColumnStats> columns;
        using TextCounts = std::map<std::string, std::uint64_t, std::less<>>;
        TextCounts first_counts, second_counts;
        std::map<std::uint64_t, std::uint64_t> numeric_counts;
    };
}
