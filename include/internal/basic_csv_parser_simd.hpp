#pragma once
/** @file
 *  @brief SIMD-accelerated skip for runs of non-special CSV bytes.
 *
 *  The stateless skip stops at any CSV sentinel. The cached reader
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

#if defined(CSV_SIMD_AVX2) || defined(CSV_SIMD_SSE2) || defined(CSV_SIMD_NEON)
#define CSV_SIMD_ENABLED 1
#else
#define CSV_SIMD_ENABLED 0
#endif

#if defined(CSV_SIMD_AVX2) || defined(CSV_SIMD_SSE2)
#include <immintrin.h>
#endif

#if defined(CSV_SIMD_NEON)
#  if defined(_MSC_VER)
#    include <arm64_neon.h>
#    include <intrin.h>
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
        // compiled with a different SIMD backend. Only block_end is needed to invalidate a block.
        struct StructuralMasks {
            size_t block_end = 0;
            std::uint32_t special = 0;
            std::uint32_t quotes = 0;
        };

#if CSV_SIMD_ENABLED
#if defined(CSV_SIMD_AVX2)
        constexpr size_t SIMD_BLOCK_SIZE = 32;
#else
        constexpr size_t SIMD_BLOCK_SIZE = 16;
#endif

        // Called only with nonzero masks. GCC/Clang's _tzcnt_u32 requires
        // -mbmi, while __builtin_ctz lets the compiler select the instruction.
        CSV_FORCE_INLINE unsigned first_mask_bit(std::uint32_t mask) noexcept {
#if defined(_MSC_VER) && defined(CSV_SIMD_NEON)
            unsigned long index;
            _BitScanForward(&index, mask);
            return static_cast<unsigned>(index);
#elif defined(_MSC_VER)
            return _tzcnt_u32(mask);
#else
            return static_cast<unsigned>(__builtin_ctz(mask));
#endif
        }

#if defined(CSV_SIMD_NEON)
        // NEON comparisons produce 0xff or 0x00 per byte. Give each lane a
        // distinct bit within its group of eight. Pairwise sums then pack
        // both comparisons at once, without carries between neighboring bits.
        CSV_FORCE_INLINE std::uint32_t pack_neon_masks(uint8x16_t special, uint8x16_t quotes) noexcept {
            static constexpr std::uint8_t bits[16] = {
                1, 2, 4, 8, 16, 32, 64, 128, 1, 2, 4, 8, 16, 32, 64, 128
            };
            const auto weights = vld1q_u8(bits);
            const auto s = vandq_u8(special, weights);
            const auto q = vandq_u8(quotes, weights);
#if defined(__aarch64__) || defined(_M_ARM64)
            const auto pairs = vpaddq_u8(s, q);
            const auto quads = vpaddq_u8(pairs, pairs);
            const auto packed = vget_low_u8(vpaddq_u8(quads, quads));
#else
            // ARMv7 has only the 64-bit pairwise add.
            const auto pairs_s = vpadd_u8(vget_low_u8(s), vget_high_u8(s));
            const auto pairs_q = vpadd_u8(vget_low_u8(q), vget_high_u8(q));
            const auto quads = vpadd_u8(pairs_s, pairs_q);
            const auto packed = vpadd_u8(quads, quads);
#endif
            // Bytes 0..3 are special low/high followed by quotes low/high.
#if defined(__ARM_BIG_ENDIAN) || defined(__ARMEB__) || defined(__AARCH64EB__)
            return vget_lane_u32(vreinterpret_u32_u8(vrev32_u8(packed)), 0);
#else
            return vget_lane_u32(vreinterpret_u32_u8(packed), 0);
#endif
        }
#endif

        // One bit per quote. Merge two masks at their actual separation so
        // overlapping loads contribute a single bit for each input byte.
        CSV_FORCE_INLINE std::uint32_t quote_masks_16(const char* first, size_t offset) noexcept {
#if defined(CSV_SIMD_NEON)
            const auto compare = [](const char* p) {
                return vceqq_u8(vld1q_u8(reinterpret_cast<const std::uint8_t*>(p)), vdupq_n_u8('"'));
            };
            const auto both = pack_neon_masks(compare(first), compare(first + offset));
            return (both & 0xffffu) | ((both >> 16) << offset);
#else
            const auto compare = [](const char* p) -> std::uint32_t {
                const auto bytes = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
                return _mm_movemask_epi8(_mm_cmpeq_epi8(bytes, _mm_set1_epi8('"')));
            };
            return compare(first) | (compare(first + offset) << offset);
#endif
        }

        CSV_FORCE_INLINE std::uint32_t quote_mask_32(const char* p) noexcept {
#if defined(CSV_SIMD_AVX2)
            const auto bytes = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p));
            return _mm256_movemask_epi8(_mm256_cmpeq_epi8(bytes, _mm256_set1_epi8('"')));
#else
            return quote_masks_16(p, 16);
#endif
        }

        // Requires 16..64 bytes. Every load stays within the field, even
        // at the end of a mapping. Overlapping positions contribute one bit.
        CSV_FORCE_INLINE std::uint64_t field_quote_mask(const char* data, size_t n) noexcept {
            if (n < 32) return quote_masks_16(data, n - 16);
            return quote_mask_32(data) | (std::uint64_t(quote_mask_32(data + n - 32)) << (n - 32));
        }

        // The caller supplies a full block. Bit i corresponds to input byte
        // pos + i on every backend, with the first byte in the least significant bit.
        CSV_FORCE_INLINE StructuralMasks classify_csv_block(
            const char* data, size_t pos, const SentinelVecs& sentinels
        ) noexcept {
            StructuralMasks result;
            result.block_end = pos + SIMD_BLOCK_SIZE;
#if defined(CSV_SIMD_AVX2)
            const auto bytes = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(data + pos));
            const auto matches = [bytes](const std::array<char, 32>& sentinel) {
                return _mm256_cmpeq_epi8(bytes,
                    _mm256_loadu_si256(reinterpret_cast<const __m256i*>(sentinel.data())));
            };
            const auto combine = [](__m256i a, __m256i b) { return _mm256_or_si256(a, b); };
#elif defined(CSV_SIMD_SSE2)
            const auto bytes = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data + pos));
            const auto matches = [bytes](const std::array<char, 32>& sentinel) {
                return _mm_cmpeq_epi8(bytes,
                    _mm_loadu_si128(reinterpret_cast<const __m128i*>(sentinel.data())));
            };
            const auto combine = [](__m128i a, __m128i b) { return _mm_or_si128(a, b); };
#else
            const auto bytes = vld1q_u8(reinterpret_cast<const std::uint8_t*>(data + pos));
            const auto matches = [bytes](const std::array<char, 32>& sentinel) {
                return vceqq_u8(bytes, vld1q_u8(reinterpret_cast<const std::uint8_t*>(sentinel.data())));
            };
            const auto combine = [](uint8x16_t a, uint8x16_t b) { return vorrq_u8(a, b); };
#endif
            const auto quotes = matches(sentinels.v_quote);
            const auto special = combine(
                combine(quotes, matches(sentinels.v_delim)),
                combine(matches(sentinels.v_cr), matches(sentinels.v_lf)));

#if defined(CSV_SIMD_AVX2)
            result.special = static_cast<std::uint32_t>(_mm256_movemask_epi8(special));
            result.quotes = static_cast<std::uint32_t>(_mm256_movemask_epi8(quotes));
#elif defined(CSV_SIMD_SSE2)
            result.special = static_cast<std::uint32_t>(_mm_movemask_epi8(special));
            result.quotes = static_cast<std::uint32_t>(_mm_movemask_epi8(quotes));
#else
            const auto packed = pack_neon_masks(special, quotes);
            result.special = packed & 0xffffu;
            result.quotes = packed >> 16;
#endif
            return result;
        }

        struct BoltBlock {
            std::uint64_t special;
            std::uint64_t quotes;

            // A half-block is one AVX2 lane or two SSE2/NEON lanes.
            static CSV_FORCE_INLINE StructuralMasks half(
                const char* bytes, size_t pos, const SentinelVecs& sentinels
            ) noexcept {
                auto low = classify_csv_block(bytes, pos, sentinels);
                IF_CONSTEXPR (SIMD_BLOCK_SIZE == 16) {
                    const auto high = classify_csv_block(bytes, pos + 16, sentinels);
                    low.special |= high.special << 16;
                    low.quotes |= high.quotes << 16;
                    low.block_end = high.block_end;
                }
                return low;
            }

            static CSV_FORCE_INLINE BoltBlock load(const char* bytes, const SentinelVecs& sentinels) noexcept {
                const auto low = half(bytes, 0, sentinels);
                const auto high = half(bytes, 32, sentinels);
                return {low.special | (std::uint64_t(high.special) << 32),
                    low.quotes | (std::uint64_t(high.quotes) << 32)};
            }

            static CSV_FORCE_INLINE unsigned first(std::uint64_t mask) noexcept {
#if defined(_MSC_VER) && defined(_M_X64)
                unsigned long index;
                _BitScanForward64(&index, mask);
                return static_cast<unsigned>(index);
#elif defined(_MSC_VER)
                const auto low = static_cast<std::uint32_t>(mask);
                return low ? first_mask_bit(low) : 32 + first_mask_bit(static_cast<std::uint32_t>(mask >> 32));
#else
                return static_cast<unsigned>(__builtin_ctzll(mask));
#endif
            }

            static CSV_FORCE_INLINE std::uint64_t parity(std::uint64_t mask) noexcept {
                mask ^= mask << 1;
                mask ^= mask << 2;
                mask ^= mask << 4;
                mask ^= mask << 8;
                mask ^= mask << 16;
                return mask ^ (mask << 32);
            }
        };

        struct BoltQuoteState {
            bool inside = false;
            bool previous_close = false;
            bool previous_special = true;

            // Validate before emitting any boundary in this block. Inside
            // a conventional quoted field each adjacent close/open pair
            // represents one doubled quote. Literal quotes need the DFA.
            CSV_FORCE_INLINE bool boundaries(BoltBlock block, std::uint64_t& separators,
                std::uint64_t& doubled) noexcept {
                const auto special = block.special;
                const auto quotes = block.quotes;
                separators = special;
                doubled = 0;
                if (quotes || inside || previous_close) {
                    const auto quoted = BoltBlock::parity(quotes) ^ (0ULL - inside);
                    const auto opens = quotes & quoted;
                    const auto closes = quotes & ~quoted;
                    if ((opens & ~((special << 1) | std::uint64_t(previous_special))) ||
                        (closes & ~(special >> 1) & (~0ULL >> 1)) ||
                        (previous_close && !(special & 1))) return false;
                    doubled = opens & ((closes << 1) | std::uint64_t(previous_close));
                    separators &= ~(quoted | quotes);
                    inside = (quoted >> 63) != 0;
                    previous_close = (closes >> 63) != 0;
                }
                previous_special = (special >> 63) != 0;
                return true;
            }
        };

        // Reuse only the block containing pos in one immutable chunk with fixed sentinels.
        // Reset block_end to zero before a new chunk. The DFA owns all quote
        // transitions and may advance over multiple bytes between calls.
        CSV_FORCE_INLINE size_t find_next_non_special(
            csv::string_view data, size_t pos, const SentinelVecs& sentinels,
            bool quoted, StructuralMasks& masks
        ) noexcept {
            if (pos >= data.size()) return pos;
            if (pos < masks.block_end && masks.block_end - pos <= SIMD_BLOCK_SIZE) {
                const size_t offset = pos - (masks.block_end - SIMD_BLOCK_SIZE);
                const std::uint32_t remaining = (quoted ? masks.quotes : masks.special) >> offset;
                if (remaining) return pos + first_mask_bit(remaining);
                pos = masks.block_end;
            }

            while (data.size() - pos >= SIMD_BLOCK_SIZE) {
                masks = classify_csv_block(data.data(), pos, sentinels);
                const std::uint32_t mask = quoted ? masks.quotes : masks.special;
                if (mask) return pos + first_mask_bit(mask);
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
#if CSV_SIMD_ENABLED
            StructuralMasks masks;
            pos = find_next_non_special(data, pos, sentinels, false, masks);
#else
            (void)data; (void)sentinels;
#endif
            return pos;
        }
    }
}
