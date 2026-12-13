#pragma once
/** @file
 *  @brief SIMD-accelerated skip for runs of non-special CSV bytes.
 *
 *  The stateless skip stops at any CSV sentinel. The cached AVX2 reader
 *  can select just the quote bits while scanning quoted content.
 *
 *  Uses 4x cmpeq rather than a lookup-table shuffle because CSV has only four
 *  sentinel characters. vpshufb (shuffle) truncates index bytes to their low
 *  nibble, causing aliasing across 16-byte boundaries and silently skipping
 *  real delimiters. The cmpeq approach is alias-free and equally fast for
 *  small sentinel sets.
 *
 *  UTF-8 safe: all CSV structural bytes are single-byte ASCII; multi-byte
 *  sequences (values > 0x7F) are never misidentified as special.
 */
#include <array>
#include <cstdint>

#include "common.hpp"

#if !defined(CSV_NO_SIMD) && (defined(__AVX2__) || (defined(_MSC_VER) && defined(_M_AVX) && _M_AVX >= 2))
#define CSV_SIMD_AVX2 1
#elif !defined(CSV_NO_SIMD) && (defined(__SSE2__) || (defined(_MSC_VER) && (defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2))))
#define CSV_SIMD_SSE2 1
#elif !defined(CSV_NO_SIMD) && (defined(__ARM_NEON) || defined(__ARM_NEON__) || defined(__aarch64__) || defined(_M_ARM64))
#define CSV_SIMD_NEON 1
#endif

#if defined(CSV_SIMD_AVX2) || defined(CSV_SIMD_SSE2)
#include <immintrin.h>
// _tzcnt_u32 in GCC/Clang headers is __attribute__(__target__("bmi")), which
// requires -mbmi at the call site. __builtin_ctz has no such restriction and
// emits BSF/TZCNT as the optimizer sees fit. MSVC's _tzcnt_u32 has no
// equivalent restriction, so keep it there.
#  ifdef _MSC_VER
#    define CSV_TZCNT32(x) _tzcnt_u32(x)
#  else
#    define CSV_TZCNT32(x) static_cast<unsigned>(__builtin_ctz(x))
#  endif
#endif

#if defined(CSV_SIMD_NEON)
#  if defined(_MSC_VER)
#    include <arm64_neon.h>
#  else
#    include <arm_neon.h>
#  endif
#endif

namespace csv {
    namespace internals {
        // Precomputed byte vectors for the four CSV sentinel bytes.
        // Constructed once per parser instance and passed by const-ref into
        // find_next_non_special, amortizing fill cost across every field scan.
        //
        // Keep the layout independent of the consuming target's ISA macros.
        // CSVReader constructors are header-defined while parser methods live
        // in csv.lib, so a consumer TU and the library TU must agree on this
        // member layout even if only the library target was compiled with AVX2.
        //
        // Store byte arrays instead of __m256i/__m128i members so parser objects
        // do not carry over-aligned SIMD members on MSVC. The scan function uses
        // unaligned SIMD loads from these arrays.
        //
        // When no_quote mode is active, set quote_char = delimiter so that
        // quote bytes are not mistakenly treated as sentinels (they are
        // NOT_SPECIAL in that mode and must not cause SIMD to stop early).
        struct SentinelVecs {
            SentinelVecs() noexcept : SentinelVecs(',', '"') {}

            SentinelVecs(char delimiter, char quote_char) noexcept {
                v_delim.fill(delimiter);
                v_quote.fill(quote_char);
                v_lf.fill('\n');
                v_cr.fill('\r');
            }

            std::array<char, 32> v_delim, v_quote, v_lf, v_cr;
        };

        static_assert(sizeof(SentinelVecs) == 128, "SentinelVecs layout must stay ISA-independent.");
        static_assert(alignof(SentinelVecs) <= alignof(void*), "SentinelVecs must not require over-aligned allocation.");

        // Scanner layout must agree across translation units, including those
        // compiled without AVX2. Only block_end is needed to invalidate a block.
        struct StructuralMasks {
            size_t block_end = 0;
            std::uint32_t special = 0;
            std::uint32_t quotes = 0;
        };

#if defined(CSV_SIMD_AVX2)
        // Each bit represents one input byte, least significant bit first.
        // The caller must have a full 32-byte block starting at pos.
        CSV_FORCE_INLINE StructuralMasks classify_csv_block(
            const char* data, size_t pos, const SentinelVecs& sentinels
        ) noexcept {
            const auto bytes = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(data + pos));
            const auto matches = [bytes](const std::array<char, 32>& sentinel) {
                return _mm256_cmpeq_epi8(bytes,
                    _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sentinel.data())));
            };
            const auto quotes = matches(sentinels.v_quote);
            const auto special = _mm256_or_si256(
                _mm256_or_si256(quotes, matches(sentinels.v_delim)),
                _mm256_or_si256(matches(sentinels.v_cr), matches(sentinels.v_lf)));

            StructuralMasks result;
            result.block_end = pos + 32;
            result.special = static_cast<std::uint32_t>(_mm256_movemask_epi8(special));
            result.quotes = static_cast<std::uint32_t>(_mm256_movemask_epi8(quotes));
            return result;
        }

        // Reuse only the block containing pos in one immutable chunk with fixed sentinels.
        // Reset block_end to zero before a new chunk. The DFA owns all quote
        // transitions and may advance over multiple bytes between calls.
        CSV_FORCE_INLINE size_t find_next_non_special(
            csv::string_view data, size_t pos, const SentinelVecs& sentinels,
            bool quoted, StructuralMasks& masks
        ) noexcept {
            if (pos >= data.size()) return pos;
            if (pos < masks.block_end && masks.block_end - pos <= 32) {
                const size_t offset = pos - (masks.block_end - 32);
                const std::uint32_t remaining = (quoted ? masks.quotes : masks.special) >> offset;
                if (remaining) return pos + CSV_TZCNT32(remaining);
                pos = masks.block_end;
            }

            while (data.size() - pos >= 32) {
                masks = classify_csv_block(data.data(), pos, sentinels);
                const std::uint32_t mask = quoted ? masks.quotes : masks.special;
                if (mask) return pos + CSV_TZCNT32(mask);
                pos = masks.block_end;
            }
            return pos; // The caller handles the sub-lane tail.
        }
#endif

        // The writer and uncached readers stop at every sentinel. The caller
        // handles the tail and any sentinel that is ordinary text in context.
        inline size_t find_next_non_special(
            csv::string_view data,
            size_t pos,
            const SentinelVecs& sentinels
        ) noexcept
        {
#if defined(CSV_SIMD_AVX2)
            StructuralMasks masks;
            return find_next_non_special(data, pos, sentinels, false, masks);
#elif defined(CSV_SIMD_SSE2)
            const __m128i v_delim = _mm_loadu_si128(reinterpret_cast<const __m128i*>(sentinels.v_delim.data()));
            const __m128i v_quote = _mm_loadu_si128(reinterpret_cast<const __m128i*>(sentinels.v_quote.data()));
            const __m128i v_lf    = _mm_loadu_si128(reinterpret_cast<const __m128i*>(sentinels.v_lf.data()));
            const __m128i v_cr    = _mm_loadu_si128(reinterpret_cast<const __m128i*>(sentinels.v_cr.data()));

            while (pos + 16 <= data.size()) {
                __m128i bytes   = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data.data() + pos));
                __m128i special = _mm_cmpeq_epi8(bytes, v_delim);
                special         = _mm_or_si128(special, _mm_cmpeq_epi8(bytes, v_quote));
                special         = _mm_or_si128(special, _mm_cmpeq_epi8(bytes, v_lf));
                special         = _mm_or_si128(special, _mm_cmpeq_epi8(bytes, v_cr));
                int mask        = _mm_movemask_epi8(special);

                if (mask != 0)
                    return pos + CSV_TZCNT32(static_cast<unsigned>(mask));
                pos += 16;
            }
#elif defined(CSV_SIMD_NEON)
            const uint8x16_t v_delim = vld1q_u8(reinterpret_cast<const uint8_t*>(sentinels.v_delim.data()));
            const uint8x16_t v_quote = vld1q_u8(reinterpret_cast<const uint8_t*>(sentinels.v_quote.data()));
            const uint8x16_t v_lf    = vld1q_u8(reinterpret_cast<const uint8_t*>(sentinels.v_lf.data()));
            const uint8x16_t v_cr    = vld1q_u8(reinterpret_cast<const uint8_t*>(sentinels.v_cr.data()));

            while (pos + 16 <= data.size()) {
                const uint8x16_t bytes = vld1q_u8(reinterpret_cast<const uint8_t*>(data.data() + pos));
                uint8x16_t special     = vceqq_u8(bytes, v_delim);
                special                = vorrq_u8(special, vceqq_u8(bytes, v_quote));
                special                = vorrq_u8(special, vceqq_u8(bytes, v_lf));
                special                = vorrq_u8(special, vceqq_u8(bytes, v_cr));

#if defined(__aarch64__) || defined(_M_ARM64)
                if (vmaxvq_u8(special) == 0) {
                    pos += 16;
                    continue;
                }
#endif

                uint8_t lanes[16];
                vst1q_u8(lanes, special);
                for (size_t i = 0; i < 16; ++i) {
                    if (lanes[i] != 0)
                        return pos + i;
                }
                pos += 16;
            }
#else
            (void)data; (void)sentinels;
#endif
            return pos;
        }
    }
}
