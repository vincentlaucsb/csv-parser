#pragma once

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string>
#include <string_view>

namespace csv_bench {
    struct IdAggregation {
        std::uint64_t rows = 0;
        std::uint64_t min_id = (std::numeric_limits<std::uint64_t>::max)();
        std::uint64_t max_id = 0;
        std::uint64_t sum = 0;

        void add(std::uint64_t id) {
            ++rows;
            min_id = (std::min)(min_id, id);
            max_id = (std::max)(max_id, id);
            sum += id;
            if (sum < id) {
                throw std::runtime_error("The id sum exceeds uint64_t.");
            }
        }

        void add(std::string_view field) {
            if (field.empty()) {
                throw std::runtime_error("Empty id field.");
            }
            std::uint64_t id = 0;
            const auto end = field.data() + field.size();
            const auto parsed = std::from_chars(field.data(), end, id);
            if (parsed.ec != std::errc{} || parsed.ptr != end) {
                throw std::runtime_error("Invalid unsigned integer in id field.");
            }
            add(id);
        }
    };

    inline void print_id_aggregation(double seconds, const IdAggregation& result,
                                     std::optional<std::size_t> chunks = {}) {
        std::cout << "{\"seconds\":" << seconds << ",\"rows\":" << result.rows
                  << ",\"min\":" << (result.rows == 0 ? 0 : result.min_id)
                  << ",\"max\":" << result.max_id << ",\"sum\":" << result.sum;
        if (chunks) std::cout << ",\"chunks\":" << *chunks;
        std::cout << "}\n";
    }

    void benchmark_vehicle_id(std::string_view engine, const std::string& path);
}
