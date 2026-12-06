#pragma once

#include <cstdint>
#include <string_view>

namespace csv_bench {
    class Fnv64 {
    public:
        void add_byte(unsigned char byte) noexcept {
            value_ ^= byte;
            value_ *= 1099511628211ULL;
        }

        void add_u64(std::uint64_t value) noexcept {
            for (int shift = 0; shift < 64; shift += 8) {
                add_byte(static_cast<unsigned char>(value >> shift));
            }
        }

        void add_field(std::string_view field) noexcept {
            add_u64(static_cast<std::uint64_t>(field.size()));
            for (unsigned char byte : field) {
                add_byte(byte);
            }
        }

        std::uint64_t value() const noexcept { return value_; }

    private:
        std::uint64_t value_ = 14695981039346656037ULL;
    };
}
