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
 *  With ASCII delimiters and quotes, UTF-8 multibyte sequences never
 *  match a sentinel. Non-ASCII delimiters match their exact byte.
 */
#include <array>
#include <cstdint>

#include "../common.hpp"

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

namespace csv { namespace internals { namespace simd {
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

    CSV_FORCE_INLINE unsigned first_mask_bit(std::uint64_t mask) noexcept {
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

#if defined(CSV_SIMD_AVX2)
    using Lane = __m256i;
    CSV_FORCE_INLINE Lane load_lane(const char* data) noexcept {
        return _mm256_loadu_si256(reinterpret_cast<const Lane*>(data));
    }
    CSV_FORCE_INLINE Lane matches(Lane bytes, const std::array<char, 32>& sentinel) noexcept {
        return _mm256_cmpeq_epi8(bytes, load_lane(sentinel.data()));
    }
    CSV_FORCE_INLINE Lane combine(Lane a, Lane b) noexcept { return _mm256_or_si256(a, b); }
#elif defined(CSV_SIMD_SSE2)
    using Lane = __m128i;
    CSV_FORCE_INLINE Lane load_lane(const char* data) noexcept {
        return _mm_loadu_si128(reinterpret_cast<const Lane*>(data));
    }
    CSV_FORCE_INLINE Lane matches(Lane bytes, const std::array<char, 32>& sentinel) noexcept {
        return _mm_cmpeq_epi8(bytes, load_lane(sentinel.data()));
    }
    CSV_FORCE_INLINE Lane combine(Lane a, Lane b) noexcept { return _mm_or_si128(a, b); }
#else
    using Lane = uint8x16_t;
    CSV_FORCE_INLINE Lane load_lane(const char* data) noexcept {
        return vld1q_u8(reinterpret_cast<const std::uint8_t*>(data));
    }
    CSV_FORCE_INLINE Lane matches(Lane bytes, const std::array<char, 32>& sentinel) noexcept {
        return vceqq_u8(bytes, load_lane(sentinel.data()));
    }
    CSV_FORCE_INLINE Lane combine(Lane a, Lane b) noexcept { return vorrq_u8(a, b); }
#endif

    // A pair fits in one integer mask on each backend. Preserve input
    // order, with the lowest bit corresponding to the first byte.
#if defined(CSV_SIMD_AVX2)
    using Mask = std::uint64_t;
#else
    using Mask = std::uint32_t;
#endif
    constexpr size_t scan_width = 2 * SIMD_BLOCK_SIZE;
    static_assert(sizeof(Mask) * 8 == scan_width, "One mask bit per input byte");

#if !defined(CSV_SIMD_NEON)
    CSV_FORCE_INLINE std::uint32_t lane_bits(Lane lane) noexcept {
#if defined(CSV_SIMD_AVX2)
        return static_cast<std::uint32_t>(_mm256_movemask_epi8(lane));
#else
        return static_cast<std::uint32_t>(_mm_movemask_epi8(lane));
#endif
    }
#endif

    CSV_FORCE_INLINE Mask pair_bits(Lane low, Lane high) noexcept {
#if defined(CSV_SIMD_NEON)
        return pack_neon_masks(low, high);
#else
        return lane_bits(low) | (Mask(lane_bits(high)) << SIMD_BLOCK_SIZE);
#endif
    }

    // Keep comparisons in vector registers until the caller needs bits.
    // Inside a quoted field a quote comparison alone can skip both lanes.
    struct Tokens {
        Lane special;
        Lane cr;
        Lane lf;
    };

    CSV_FORCE_INLINE Tokens classify(Lane bytes, Lane quotes, const SentinelVecs& sentinels) noexcept {
        const auto cr = matches(bytes, sentinels.v_cr);
        const auto lf = matches(bytes, sentinels.v_lf);
        const auto fields = combine(quotes, matches(bytes, sentinels.v_delim));
        return {combine(fields, combine(cr, lf)), cr, lf};
    }

    struct LaneMasks {
        std::uint32_t special;
        std::uint32_t quotes;
    };

    // The DFA skip caches a single lane. It needs only structural and
    // quote positions, even when a field crosses several lanes.
    CSV_FORCE_INLINE LaneMasks classify_csv_block(
        const char* data, size_t pos, const SentinelVecs& sentinels
    ) noexcept {
        const auto bytes = load_lane(data + pos);
        const auto quotes = matches(bytes, sentinels.v_quote);
        const auto tokens = classify(bytes, quotes, sentinels);
#if defined(CSV_SIMD_NEON)
        const auto packed = pack_neon_masks(tokens.special, quotes);
        return {packed & 0xffffu, packed >> 16};
#else
        return {lane_bits(tokens.special), lane_bits(quotes)};
#endif
    }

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
            const auto lane = classify_csv_block(data.data(), pos, sentinels);
            masks.block_end = pos + SIMD_BLOCK_SIZE;
            masks.special = lane.special;
            masks.quotes = lane.quotes;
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
}}}
