#include "analysis.hpp"

#include <algorithm>
#include <charconv>
#include <iomanip>
#include <iostream>
#include <stdexcept>

namespace csv_bench {
    Analysis::Analysis(std::string_view workload) {
        if (workload == "payroll") {
            first = "Entity Name";
            second = "Position";
        } else if (workload == "quoted") {
            first = "state";
            second = "quantity";
            numeric = true;
        } else if (workload != "profile") {
            throw std::invalid_argument("Expected profile, payroll or quoted");
        }
    }

    static void count_text(Analysis::TextCounts& counts, std::string_view key) {
        auto it = counts.lower_bound(key);
        if (it == counts.end() || it->first != key)
            it = counts.emplace_hint(it, std::string(key), 0);
        ++it->second;
    }

    // Every adapter, including the Rust callback, enters this compiled loop.
    void Analysis::add(const Cell* fields, std::size_t count) {
        if (!first) {
            if (count != columns.size()) throw std::runtime_error("Record width changed");
            std::uint64_t length = 0;
            for (std::size_t i = 0; i < count; ++i) {
                auto& col = columns[i];
                const std::uint64_t bytes = fields[i].size;
                col.empty += bytes == 0;
                col.longest = std::max(col.longest, bytes);
                col.bytes += bytes;
                length += bytes;
            }
            longest = std::max(longest, length);
        } else {
            if (count != 2) throw std::runtime_error("Expected two frequency columns");
            count_text(first_counts, fields[0].text());
            const auto value = fields[1].text();
            if (numeric) {
                if (value.empty()) throw std::runtime_error("Missing quantity");
                std::uint64_t key;
                const auto end = value.data() + value.size();
                const auto result = std::from_chars(value.data(), end, key);
                if (result.ec != std::errc{} || result.ptr != end)
                    throw std::runtime_error("Invalid quantity");
                ++numeric_counts[key];
            } else {
                count_text(second_counts, value);
            }
        }
        ++rows;
    }

    // Serialize complete results after timing. Hex keeps arbitrary field bytes
    // and embedded delimiters unambiguous without assuming a text encoding.
    void Analysis::print(double seconds) const {
        std::cout << std::setprecision(17) << seconds << '\t' << chunks << '\n'
                  << rows << '\t' << columns.size() << '\t' << longest << '\n';
        for (const auto& col : columns)
            std::cout << col.empty << '\t' << col.longest << '\t' << col.bytes << '\n';
        auto write = [](char id, const TextCounts& counts) {
            constexpr auto digits = "0123456789abcdef";
            for (const auto& [key, count] : counts) {
                std::cout << id << '\t';
                for (unsigned char c : key) std::cout << digits[c >> 4] << digits[c & 15];
                std::cout << '\t' << count << '\n';
            }
        };
        write('a', first_counts);
        write('b', second_counts);
        for (const auto& [key, count] : numeric_counts)
            std::cout << "n\t" << key << '\t' << count << '\n';
    }
}
