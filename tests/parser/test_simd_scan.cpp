#include <catch2/catch_all.hpp>
#include "internal/simd/blocks.hpp"

#include <string>

using namespace csv;
using namespace csv::internals;
using namespace csv::internals::simd;

#if CSV_SIMD_ENABLED

TEST_CASE("Paired masks preserve every byte position across unaligned loads", "[simd][bolt]") {
    const SentinelVecs sentinels(',', '"');
    std::string input(2 * scan_width, 'x');
    for (size_t start = 0; start < scan_width; ++start) {
        for (size_t bit = 0; bit < scan_width; ++bit) {
            const auto other = (bit + 17) % scan_width;
            input[start + bit] = '"';
            input[start + other] = ',';
            const auto low = load_lane(input.data() + start);
            const auto high = load_lane(input.data() + start + SIMD_BLOCK_SIZE);
            const auto low_quotes = matches(low, sentinels.v_quote);
            const auto high_quotes = matches(high, sentinels.v_quote);
            const auto left = classify(low, low_quotes, sentinels);
            const auto right = classify(high, high_quotes, sentinels);
            const auto quote = Mask{1} << bit;
            const auto special = quote | (Mask{1} << other);
            if (pair_bits(low_quotes, high_quotes) != quote ||
                pair_bits(left.special, right.special) != special) {
                CAPTURE(start, bit);
                FAIL("A byte was lost or reordered while combining lanes");
            }
            input[start + bit] = input[start + other] = 'x';
        }
    }
    SUCCEED();
}

// find_next_non_special is SIMD-only: it fast-forwards through complete lanes
// that contain no sentinel bytes, then returns. The caller's scalar loop handles
// the sub-lane tail. When data is shorter than one lane, the function is a noop.

TEST_CASE("SIMD skip returns end for lane-aligned non-special run", "[simd][parser]") {
    // 512 bytes is a multiple of both SIMD block widths (16 and 32 bytes),
    // so the function processes every byte and reaches the end.
    const SentinelVecs sentinels(',', '"');

    std::string data(512, 'a');
    const auto pos = find_next_non_special(data, 0, sentinels);

    REQUIRE(pos == data.size());
}

TEST_CASE("SIMD skip returns pos unchanged when data shorter than one lane", "[simd][parser]") {
    const SentinelVecs sentinels(',', '"');

    std::string data(8, 'x');
    const auto pos = find_next_non_special(data, 3, sentinels);

    REQUIRE(pos == 3);
}

TEST_CASE("SIMD skip finds delimiter at key boundary offsets", "[simd][parser]") {
    const SentinelVecs sentinels(',', '"');

    const size_t target = GENERATE(0u, 1u, 15u, 16u, 17u, 31u, 32u, 33u, 63u, 64u, 95u);

    std::string data(128, 'x');
    data[target] = ',';

    const auto pos = find_next_non_special(data, 0, sentinels);
    REQUIRE(pos == target);
}

TEST_CASE("SIMD skip respects start offset", "[simd][parser]") {
    const SentinelVecs sentinels(',', '"');

    std::string data(160, 'z');
    data[12] = ',';
    data[97] = ',';

    const auto pos = find_next_non_special(data, 20, sentinels);
    REQUIRE(pos == 97);
}

TEST_CASE("SIMD skip handles custom delimiter and quote", "[simd][parser]") {
    const SentinelVecs sentinels('|', '~');

    std::string data(128, 'm');
    data[41] = '|';
    data[88] = '~';

    SECTION("Custom delimiter found first") {
        const auto pos = find_next_non_special(data, 0, sentinels);
        REQUIRE(pos == 41);
    }

    SECTION("Custom quote found from later start") {
        const auto pos = find_next_non_special(data, 42, sentinels);
        REQUIRE(pos == 88);
    }
}

TEST_CASE("SIMD no_quote sentinel config ignores quote bytes", "[simd][parser]") {
    // Simulates no_quote mode: SentinelVecs constructed with delimiter as dummy
    // for the quote slot. SIMD must not stop at '"' bytes because v_quote
    // broadcasts ',' (same as v_delim), so only real ',' bytes halt the scan.
    // 128 bytes with sentinel at 99 is well within SIMD range.
    const SentinelVecs sentinels(',', ',');

    std::string data(128, 'a');
    data[10] = '"';   // quote chars scattered through field -- must NOT stop SIMD
    data[33] = '"';
    data[65] = '"';
    data[99] = ',';   // real delimiter -- must stop here

    const auto pos = find_next_non_special(data, 0, sentinels);
    REQUIRE(pos == 99);
}

TEST_CASE("SIMD skip treats UTF-8 bytes as non-special content", "[simd][parser]") {
    const SentinelVecs sentinels(',', '"');

    std::string data;
    data.reserve(192);

    for (size_t i = 0; i < 64; ++i) {
        data.push_back(static_cast<char>(0xC3));
        data.push_back(static_cast<char>(0xA9));
        data.push_back('a');
    }

    const auto pos = find_next_non_special(data, 0, sentinels);
    REQUIRE(pos == data.size());
}

TEST_CASE("SIMD masks classify every byte in every bit position", "[simd][parser]") {
    // Exercise unaligned blocks, high bytes, the top bit and the no-quote convention.
    const char delimiter = '|';
    const char quote = GENERATE('~', '|');
    const SentinelVecs sentinels(delimiter, quote);
    std::string input(2 * SIMD_BLOCK_SIZE - 1, 'x');
    for (size_t bit = 0; bit < SIMD_BLOCK_SIZE; ++bit) {
        for (unsigned byte = 0; byte < 256; ++byte) {
            const char ch = static_cast<char>(byte);
            input[2 * bit] = ch;
            const auto masks = classify_csv_block(input.data(), bit, sentinels);
            const auto lane = load_lane(input.data() + bit);
            const auto tokens = classify(lane, matches(lane, sentinels.v_quote), sentinels);
            const auto lines = pair_bits(tokens.cr, tokens.lf);
            const std::uint32_t flag = std::uint32_t{1} << bit;
            const bool special = ch == delimiter || ch == quote || ch == '\n' || ch == '\r';
            const Mask expected = ch == '\r' ? flag : (ch == '\n' ? Mask(flag) << SIMD_BLOCK_SIZE : 0);
            if (masks.special != (special ? flag : 0u) || masks.quotes != (ch == quote ? flag : 0u) ||
                lines != expected) {
                CAPTURE(bit, byte, quote, masks.special, masks.quotes, lines);
                FAIL("SIMD sentinel bit differs from byte classification");
            }
            input[2 * bit] = 'x';
        }
    }
    SUCCEED();
}

TEST_CASE("SIMD packs simultaneous structural and quote hits without cross-lane carries", "[simd][parser]") {
    // Every possible 16-bit pattern, including adjacent hits across the two
    // groups of eight summed by NEON. Fill the rest of an AVX2 block with data.
    const SentinelVecs sentinels(',', '"');
    std::string input(SIMD_BLOCK_SIZE, 'x');
    for (std::uint32_t bits = 0; bits <= 0xffffu; ++bits) {
        const std::uint32_t quotes = (bits >> 8) | ((bits & 0xffu) << 8);
        for (unsigned i = 0; i < 16; ++i) {
            const auto bit = std::uint32_t{1} << i;
            input[i] = (quotes & bit) ? '"' : ((bits & bit) ? ',' : 'x');
        }
        const auto masks = classify_csv_block(input.data(), 0, sentinels);
        if (masks.special != (bits | quotes) || masks.quotes != quotes) {
            CAPTURE(bits, quotes, masks.special, masks.quotes);
            FAIL("SIMD packed overlapping masks incorrectly");
        }
    }
    SUCCEED();
}

TEST_CASE("SIMD skip reuses a block across quote changes and cursor jumps", "[simd][parser]") {
    const SentinelVecs sentinels(',', '"');
    StructuralMasks masks;
    constexpr size_t first_end = 3 + SIMD_BLOCK_SIZE;
    constexpr size_t second_start = first_end + 1;
    constexpr size_t second_end = second_start + SIMD_BLOCK_SIZE;
    std::string input(second_end + 2, 'a');
    input[4] = input[6] = input[15] = ',';
    input[5] = input[9] = input[10] = input[14] = '"';
    input[11] = '\r';
    input[12] = '\n';
    input[first_end - 1] = input[first_end] = '"';
    input[second_start] = ',';
    input[second_end - 1] = '"';
    auto skip = [&](size_t pos, bool quoted) {
        return find_next_non_special(input, pos, sentinels, quoted, masks);
    };
    REQUIRE(skip(3, false) == 4);
    REQUIRE(masks.block_end == first_end);
    CHECK(skip(6, true) == 9);
    CHECK(skip(11, true) == 14);
    CHECK(skip(15, false) == 15);
    CHECK(skip(16, false) == first_end - 1);
    CHECK(masks.block_end == first_end);
    // A doubled quote straddles the end of the block. Resume past both bytes.
    CHECK(skip(second_start, true) == second_end - 1);
    CHECK(masks.block_end == second_end);
    CHECK(skip(second_end, false) == second_end);
    CHECK(skip(input.size(), false) == input.size());
    CHECK(skip(input.size() + 1, false) == input.size() + 1);

    // A probe before the cached block must ignore its stale bits.
    CHECK(skip(3, false) == 4);

    // A new source window can reuse the same allocation at the same offset.
    masks.block_end = 0;
    input[4] = 'x';
    CHECK(skip(3, false) == 5);
    CHECK(masks.block_end == first_end);
}

TEST_CASE("SIMD cached skip agrees with a scalar search through every tail length", "[simd][parser]") {
    const char quote = GENERATE('"', ';');
    const SentinelVecs sentinels(';', quote);
    const std::string pattern = std::string(69, 'a') + ";\r\n\"b;c\"\"\xC3\xA9\";\n";
    const std::string input = std::string(SIMD_BLOCK_SIZE, ';') + pattern + pattern;
    for (size_t start = 0; start < SIMD_BLOCK_SIZE; ++start) {
        for (size_t size = start; size <= input.size(); ++size) {
            const csv::string_view view(input.data(), size);
            const size_t limit = size - (size - start) % SIMD_BLOCK_SIZE;
            StructuralMasks masks;
            // Resume from each result, just as the DFA consumes a sentinel.
            for (size_t pos = start; pos <= size;) {
                const bool quoted = quote != ';' && (pos + size) % 2 != 0;
                size_t expected = pos;
                while (expected < limit) {
                    const char ch = input[expected];
                    if (ch == quote || (!quoted && (ch == ';' || ch == '\r' || ch == '\n'))) break;
                    ++expected;
                }
                const auto actual = find_next_non_special(view, pos, sentinels, quoted, masks);
                if (actual != expected) {
                    CAPTURE(start, size, pos, quote, quoted, actual, expected);
                    FAIL("Cached skip disagrees with the scalar search");
                }
                pos = actual + 1;
            }
        }
    }
    SUCCEED();
}
#endif
