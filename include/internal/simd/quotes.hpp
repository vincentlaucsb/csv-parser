#pragma once

#include "scan.hpp"
#include <algorithm>
#include <cstring>

namespace csv { namespace internals { namespace simd {
#if CSV_SIMD_ENABLED
#if defined(CSV_SIMD_NEON)
    CSV_FORCE_INLINE uint8x16_t compare_quotes_16(const char* p, char quote) noexcept {
        return vceqq_u8(load_lane(p), vdupq_n_u8(static_cast<std::uint8_t>(quote)));
    }
#else
    CSV_FORCE_INLINE std::uint32_t compare_quotes_16(const char* p, char quote) noexcept {
        const auto bytes = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
        return _mm_movemask_epi8(_mm_cmpeq_epi8(bytes, _mm_set1_epi8(quote)));
    }
#endif

    // One bit per quote. Merge two masks at their actual separation so
    // overlapping loads contribute a single bit for each input byte.
    CSV_FORCE_INLINE std::uint32_t quote_masks_16(const char* first, size_t offset, char quote) noexcept {
        const auto low = compare_quotes_16(first, quote);
        const auto high = compare_quotes_16(first + offset, quote);
#if defined(CSV_SIMD_NEON)
        const auto both = pack_neon_masks(low, high);
        return (both & 0xffffu) | ((both >> 16) << offset);
#else
        return low | (high << offset);
#endif
    }

    CSV_FORCE_INLINE std::uint32_t quote_mask_32(const char* p, char quote) noexcept {
#if defined(CSV_SIMD_AVX2)
        const auto bytes = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p));
        return _mm256_movemask_epi8(_mm256_cmpeq_epi8(bytes, _mm256_set1_epi8(quote)));
#else
        return quote_masks_16(p, 16, quote);
#endif
    }

    // Requires 16..64 bytes. Every load stays within the field, even
    // at the end of a mapping. Overlapping positions contribute one bit.
    CSV_FORCE_INLINE std::uint64_t field_quote_mask(const char* data, size_t n, char quote) noexcept {
        if (n < 32) return quote_masks_16(data, n - 16, quote);
        return quote_mask_32(data, quote) | (std::uint64_t(quote_mask_32(data + n - 32, quote)) << (n - 32));
    }
#endif

    inline size_t compact_doubled_quotes(
        csv::string_view field,
        char* out,
        const ParseFlagMap& parse_flags
    ) noexcept {
        const char quote = parse_flags.quote;
        size_t read = 0, used = 0;
#if CSV_SIMD_ENABLED
        const size_t n = field.size();
        if (n >= 16) {
            const char* src = field.data();
            do {
                const size_t base = read;
                const size_t width = (std::min)(n - base, size_t(64));
                const auto quotes = field_quote_mask(src + base, width, quote);
                std::uint64_t pairs = quotes & (quotes >> 1);
                // Many tiny copies cost more than scalar decoding.
                if (n > 64 && (pairs & (pairs - 1))) break;
                while (pairs) {
                    const unsigned pos = first_mask_bit(pairs);
                    const size_t bytes = base + pos + 1 - read;
                    std::memcpy(out + used, src + read, bytes);
                    used += bytes;
                    read = base + pos + 2;
                    // Never pair the second quote again in a longer run.
                    pairs &= ~(std::uint64_t(3) << pos);
                }
                // Leave the last byte for the next block if it could
                // begin a pair. A pair ending there already consumed it.
                size_t end = base + width;
                if (end < n && read < end && src[end - 1] == quote) --end;
                if (read < end) std::memcpy(out + used, src + read, end - read);
                used += end - read;
                read = end;
            } while (n - read >= 16);
        }
#endif
        while (read < field.size()) {
            const bool doubled_quote = field[read] == quote
                && read + 1 < field.size()
                && field[read + 1] == quote;
            out[used++] = field[read];
            read += doubled_quote ? 2 : 1;
        }
        return used;
    }
}}}
