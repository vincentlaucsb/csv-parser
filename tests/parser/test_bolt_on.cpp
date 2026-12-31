#include "../shared/generated_file.hpp"
#include "../shared/reader_sources.hpp"
#include "internal/parser/core.hpp"

#include <array>
#include <random>

using namespace csv;
using namespace csv::internals;

namespace {
    // Include the exact field offsets (even for empty fields) and raw
    // boundaries. Equal decoded rows alone could hide a replayed event.
    struct Trace {
        using Sink = std::vector<std::array<size_t, 5>>;
#if CSV_SIMD_ENABLED
        simd::BlockCursor cursor{};
        friend simd::BlockCursor* resume_cursor(Trace& trace) { return &trace.cursor; }
#endif
        Sink* events = nullptr;
        void set_output(Sink& sink) { events = &sink; }
        template<class... Args> void begin_chunk(Args&&...) {}
        size_t try_scalar(size_t, size_t) { return 0; }
        void push_field(size_t row, size_t column, size_t offset, size_t length, bool doubled) {
            events->push_back({{row, column, offset, length, size_t(doubled)}});
        }
        void end_row(size_t row, size_t end, size_t width) {
            events->push_back({{row, end, width, 0, 2}});
        }
    };

    Trace::Sink trace(csv::string_view input, ParserDFAState initial, bool reference, size_t limit) {
        // A trim marker absent from the corpus forces the unchanged DFA.
        WhitespaceMap whitespace{};
        whitespace[1 + CHAR_OFFSET] = reference;
        CSVScanner<Trace> scanner(make_parse_flags(',', '"'), whitespace);
        Trace::Sink events;
        const ParserChunkOptions options(initial, 731);
        auto result = limit ? scanner.parse_prefix(input, {}, events, options, limit, true)
                            : scanner.parse_chunk(input, {}, events, options);
        for (;;) {
            const auto state = result.ending_state;
            events.push_back({{result.first_row_raw_end, result.complete_prefix_length,
                size_t(state.quote_escape), size_t(state.pending_quote), 3 + size_t(state.pending_linefeed)}});
            if (!limit) {
                scanner.end_feed();
                break;
            }
            if (!result.complete_prefix_length) break;
            result = scanner.resume_prefix(events, true);
        }
        return events;
    }

    void compare_trace(csv::string_view input, ParserDFAState state = {}, size_t limit = 0) {
        const auto actual = trace(input, state, false, limit);
        const auto expected = trace(input, state, true, limit);
        REQUIRE(actual == expected);
    }
}

#if CSV_SIMD_ENABLED
TEST_CASE("A bounded batch saves the first unconsumed separator", "[simd][bolt]") {
    CSVScanner<Trace> scanner(make_parse_flags(',', '"'), WhitespaceMap{});
    Trace::Sink events;
    const std::string input = "start\n1,a\n2,b\r\n3,c\n" + std::string(64, 'x');
    const auto batch = scanner.parse_prefix(input, {}, events, {}, 3, true);
    REQUIRE(batch.complete_prefix_length == 15);
    CHECK(batch.first_row_raw_end == 5);
    auto& cursor = scanner.output_policy().cursor;
    REQUIRE(cursor.width == simd::scan_width);
    CHECK(cursor.base == 6);
    CHECK(simd::first_mask_bit(cursor.separators) == 10);
    if (GENERATE(false, true)) {
        // A different SIMD width must reclassify from the row boundary.
        cursor.width = simd::scan_width == 64 ? 32 : 64;
        cursor.separators &= cursor.separators - 1;
    }
    const auto next = scanner.resume_prefix(events, true);
    CHECK(next.first_row_raw_end == 3);
    CHECK(next.complete_prefix_length == 4);
    CHECK(events.size() == 11);
}
#endif

#if CSV_SIMD_ENABLED
TEST_CASE("A SIMD block returns the first unfinished field for the resolved dialect", "[simd][bolt]") {
    const char delimiter = GENERATE('\t', '|', ';', '\xfe');
    const char quote = GENERATE('"', '\'');
    const auto flags = make_parse_flags(delimiter, quote);
    const simd::SentinelVecs sentinels(delimiter, quote);
    const simd::BlockParser blocks(flags, sentinels);
    std::string bytes = "literal,comma";
    const size_t first = bytes.size();
    bytes += delimiter;
    bytes += quote;
    bytes += std::string(simd::scan_width - 1 - bytes.size(), 'x');
    bytes += std::string(2, quote) + delimiter + "\r\n" + quote;
    const size_t second = bytes.size();
    bytes += delimiter;
    // The next mask contains two row endings and part of a third row.
    bytes += "tail\nleft";
    bytes += delimiter;
    bytes += "right\r";
    const size_t unfinished = bytes.size();
    bytes += std::string(65, 'z');
    Trace::Sink events;
    Trace output;
    output.set_output(events);
    const auto resume = blocks.parse(bytes, 0, output);
    const size_t row = second + 6;
    const Trace::Sink expected{
        {{0, 0, 0, first, 0}},
        {{0, 1, first + 2, second - first - 3, 1}},
        {{0, 2, second + 1, 4, 0}},
        {{0, second + 5, 3, 0, 2}},
        {{row, 0, 0, 4, 0}},
        {{row, 1, 5, 5, 0}},
        {{row, unfinished - 1, 2, 0, 2}}
    };
    CHECK(events == expected);
    CHECK(resume.row_start == unfinished);
    CHECK(resume.field_count == 0);
    CHECK(resume.next == unfinished);
    CHECK_FALSE(resume.pending_linefeed);
}

TEST_CASE("SIMD consumes CRLF once across lanes and source windows", "[simd][bolt]") {
    const auto flags = make_parse_flags('\t', '"');
    const simd::SentinelVecs sentinels(flags.delimiter, flags.quote);
    const simd::BlockParser parser(flags, sentinels);
    const size_t cr = GENERATE(15u, 31u, 63u, 127u, 255u);
    const std::string prefix = std::string(cr, 'a') + "\r";
    Trace::Sink events;
    Trace output;
    output.set_output(events);
    const auto result = parser.parse(prefix + "\nb\tc\r\n" + std::string(64, 'z'), 0, output);
    const Trace::Sink expected{
        {{0, 0, 0, cr, 0}}, {{0, cr, 1, 0, 2}},
        {{cr + 2, 0, 0, 1, 0}}, {{cr + 2, 1, 2, 1, 0}}, {{cr + 2, cr + 5, 2, 0, 2}}
    };
    CHECK(events == expected);
    CHECK(result.next == cr + 7);
    CHECK_FALSE(result.pending_linefeed);

    if (prefix.size() % simd::scan_width == 0) {
        events.clear();
        const auto pending = parser.parse(prefix, 0, output);
        REQUIRE(events.size() == 2);
        CHECK(pending.next == prefix.size());
        CHECK(pending.pending_linefeed);
    }
}
#endif

TEST_CASE("Skipping wide fields preserves escapes and ambiguous quote recovery", "[simd][bolt]") {
    const std::string plain(4096, 'x');
    const std::string quoted = plain + ",\r\n" + plain;
    for (size_t offset = 0; offset < 64; ++offset) {
        CAPTURE(offset);
        const auto prefix = "header,row\n" + std::string(offset, 'p');
        compare_trace(prefix + plain + ",\"a\"\"" + quoted + "\",last\r\n");
        // A possible closing quote followed by plain bytes must resume
        // the DFA at the field start, even across a full run of text.
        compare_trace(prefix + ",\"q\"" + plain + "\",end\n");
        compare_trace(prefix + plain + "\"literal," + plain + "\r\n");
    }
}

TEST_CASE("The SIMD block parser preserves field events, tails and pending states", "[bolt]") {
    for (size_t alignment = 0; alignment < 64; ++alignment) {
        CAPTURE(alignment);
        const auto input = "prefix,0\n" + std::string(alignment, 'x') +
            ",,\"\",\"a\"\"\"\"b,\r\nz\",\r\n\n" + std::string(300, 'y') +
            ",\"a\"\"b\",c\rx,\"multi\nline\",z\n\"bad\"x,more\nstill\",tail\nend,";
        compare_trace(input);
        // The escape must survive blocks with no separator and must not
        // leak into the next field when the comma lands at bit zero.
        compare_trace("id,note\n\"x\"\"" + std::string(128 + alignment, 'z') +
            "\",plain\n" + std::string(64, 'y') + ",tail\n");
        compare_trace(input, {}, 1);
        compare_trace(input, {}, 2);
        compare_trace(input, {}, 3);
        for (size_t split = 0; split < input.size(); ++split) {
            const auto byte = input[split];
            if (byte != '"' && byte != '\r' && byte != '\n') continue;
            CAPTURE(split);
            const csv::string_view bytes(input);
            compare_trace(bytes.substr(0, split));
            compare_trace(bytes.substr(0, split + 1));
            compare_trace(bytes.substr(split), ParserDFAState(true));
            compare_trace(bytes.substr(split + 1), ParserDFAState(true, true));
            compare_trace(bytes.substr(split + 1), ParserDFAState(false, false, true));
        }
    }

    std::mt19937 random(81191);
    const std::string alphabet = std::string("a,b,,x\"\"\n\r ") + '\0' + "\xff\xc3\xa9";
    for (size_t trial = 0; trial < 5000; ++trial) {
        CAPTURE(trial);
        std::string input = "first,record\n";
        const size_t length = 64 + random() % 768;
        for (size_t i = 0; i < length; ++i) input += alphabet[random() % alphabet.size()];
        compare_trace(input);
        compare_trace(input, {}, 1);
    }
}

TEST_CASE("Doubled quotes decode once across mask boundaries and scalar tails", "[bolt]") {
    // Row and bound output share this decoder, so comparing those two
    // paths alone would miss a skipped or repeated quote in both.
    const char quote = GENERATE('"', '\'');
    const auto flags = make_parse_flags(',', quote);
    for (size_t prefix = 0; prefix < 130; ++prefix) {
        for (size_t run : {1u, 2u, 3u, 4u, 67u}) {
            for (size_t suffix : {0u, 1u, 15u, 16u, 65u, 129u}) {
                const auto left = std::string(prefix, 'x');
                const auto right = std::string(suffix, '\0');
                const auto field = left + std::string(run, quote) + right;
                const auto expected = left + std::string((run + 1) / 2, quote) + right;
                std::string decoded(field.size() + 1, '?');
                const auto used = simd::compact_doubled_quotes(field, &decoded[0], flags);
                CAPTURE(prefix, run, suffix, quote);
                REQUIRE(used == expected.size());
                CHECK(decoded[used] == '?');
                CHECK(decoded.compare(0, used, expected) == 0);
            }
        }
    }
}

TEST_CASE("Packed fields retain decoded bytes and source offsets across worker seams", "[bolt]") {
    static csv_test::GeneratedFile csv_file("bolt.csv"), tsv_file("bolt.tsv");
    const char delimiter = GENERATE(',', '\t');
    auto& fixture = delimiter == ',' ? csv_file : tsv_file;
    const size_t count = 500000;
    std::string header = "\xef\xbb\xbfid,note,empty,end\r\n";
    std::replace(header.begin(), header.end(), ',', delimiter);
    const auto& path = fixture.path([&](std::ostream& out) {
        out << header;
        for (size_t i = 0; i < count; ++i) {
            out << i << delimiter << '"' << std::string(i % 129, 'x') << "\"\"a,"
                << delimiter << "\r\nb\"" << delimiter << delimiter << "tail-" << i;
            if (i + 1 != count) out << (i % 3 == 0 ? "\r\n" : (i % 3 == 1 ? "\n" : "\r"));
        }
    });
    CSVFormat format;
    CSVError error;
    REQUIRE(format.try_delimiter(delimiter, error));
    format.header_row(0).threading(false);
#if CSV_ENABLE_THREADS
    const bool parallel = GENERATE(false, true);
    format.threading(parallel).speculative_parallel_threads(parallel ? 4 : 1)
        .speculative_parallel_min_bytes(0);
#endif
    auto check = [&](CSVReader& reader) {
        CSVRow row, retained;
        size_t offset = header.size();
        for (size_t i = 0; i < count; ++i) {
            const auto id = std::to_string(i);
            const auto note = std::string(i % 129, 'x') + "\"a," + delimiter + "\r\nb";
            const auto tail = "tail-" + id;
            const size_t length = id.size() + note.size() + tail.size() + 6;
            if (!reader.try_read_row(row, error) || row.size() != 4 || row.byte_offset() != offset ||
                row.raw_length() != length || row.try_field(0, error).get_sv() != id ||
                row.try_field(1, error).get_sv() != note || !row.try_field(2, error).get_sv().empty() ||
                row.try_field(3, error).get_sv() != tail) {
                CAPTURE(i, offset, length, error.message());
                FAIL("Incorrect packed record");
            }
            if (i == 0) retained = row;
            offset += length + (i % 3 == 0 ? 2 : 1);
        }
        CHECK_FALSE(reader.try_read_row(row, error));
        CHECK_FALSE(error);
        CHECK(retained.try_field(1, error).get_sv() == std::string("\"a,") + delimiter + "\r\nb");
#if CSV_ENABLE_THREADS
        if (parallel) CHECK(reader.speculative_diagnostics().chunks > 0);
#endif
    };
#if !defined(__EMSCRIPTEN__)
    SECTION("Memory-mapped file") {
        auto reader = CSVReader::try_open(path, error, format);
        REQUIRE(reader);
        check(*reader);
    }
#endif
    SECTION("File stream") {
        std::ifstream input(path, std::ios::binary);
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        check(*reader);
    }
}

TEST_CASE("The SIMD block parser and the DFA agree on decoded rows and width errors", "[bolt]") {
    const char delimiter = GENERATE(',', '\t', ';', '|');
    const char marker = (delimiter == ',' || delimiter == '\t') ? '"' : '\'';
    const bool strict = GENERATE(true, false);
    CSVFormat format;
    CSVError setup;
    REQUIRE(format.try_delimiter(delimiter, setup));
    REQUIRE(format.try_quote(marker, setup));
    format.header_row(0).threading(false).variable_columns(
        strict ? VariableColumnPolicy::THROW : VariableColumnPolicy::KEEP);
    CSVFormat reference = format;
    REQUIRE(reference.try_trim({'\1'}, setup));

    std::string bytes = "\xef\xbb\xbf" "a,b,c\r\n";
    std::mt19937 random(307);
    for (size_t i = 0; i < 2048; ++i) {
        bytes += std::to_string(i) + ",\"";
        const size_t length = random() % 256;
        for (size_t n = 0; n < length; ++n) {
            const char byte = "ab,c\"\n\r\xff\0"[random() % 9];
            if (byte == '"') bytes += '"';
            bytes += byte;
        }
        bytes += "\",\n";
    }
    bytes += "x,\"literal\"suffix\",z\r\nshort,row\r\n,,\"unterminated";
    std::replace(bytes.begin(), bytes.end(), ',', delimiter);
    std::replace(bytes.begin(), bytes.end(), '"', marker);
    csv_test::for_reader_sources(bytes, format, [&](CSVReader& reader, CSVError& error) {
        std::istringstream stream(bytes);
        CSVError other;
        auto control = CSVReader::try_open(stream, other, reference);
        REQUIRE(control);
        CSVRow actual, expected;
        while (control->try_read_row(expected, other)) {
            REQUIRE(reader.try_read_row(actual, error));
            REQUIRE(actual.byte_offset() == expected.byte_offset());
            REQUIRE(actual.raw_length() == expected.raw_length());
            REQUIRE(actual.size() == expected.size());
            for (size_t i = 0; i < expected.size(); ++i)
                REQUIRE(actual.try_field(i, error).get_sv() == expected.try_field(i, other).get_sv());
        }
        REQUIRE_FALSE(reader.try_read_row(actual, error));
        CHECK(error.code == other.code);
        CHECK(error.message() == other.message());
        CHECK(bool(error) == strict);
    });
}

TEST_CASE("With quoting disabled SIMD treats quotes as text and tabs as boundaries", "[bolt]") {
    CSVFormat format;
    CSVError setup;
    REQUIRE(format.try_delimiter('\t', setup));
    format.quote(false).header_row(0).threading(false);
    const std::string first = "\"literal,comma\"";
    const std::string middle = std::string(79, 'b') + "\"\"";
    std::string bytes = "id\ttext\tsuffix\r\n";
    for (size_t i = 0; i < 128; ++i)
        bytes += first + '\t' + middle + '\t' + std::to_string(i) + "\r\n";
    csv_test::for_reader_sources(bytes, format, [&](CSVReader& reader, CSVError& error) {
        CSVRow row;
        for (size_t i = 0; i < 128; ++i) {
            REQUIRE(reader.try_read_row(row, error));
            REQUIRE(row.size() == 3);
            CHECK(row.try_field(0, error).get_sv() == first);
            CHECK(row.try_field(1, error).get_sv() == middle);
            CHECK(row.try_field(2, error).get_sv() == std::to_string(i));
        }
        CHECK_FALSE(reader.try_read_row(row, error));
        CHECK_FALSE(error);
    });
}

TEST_CASE("A zero budget neither consumes nor publishes a row", "[bolt]") {
    CSVScanner<Trace> scanner(make_parse_flags(',', '"'), WhitespaceMap{});
    Trace::Sink events;
    auto result = scanner.parse_prefix("abc,def\n", {}, events, {}, 0, true);
    CHECK(result.complete_prefix_length == 0);
    CHECK(result.first_row_raw_end == ParserChunkResult::no_row);
    CHECK(events.empty());
    result = scanner.resume_prefix(events, true);
    CHECK(result.complete_prefix_length == 8);
    CHECK(result.first_row_raw_end == 7);
    CHECK(scanner.resume_prefix(events, true).complete_prefix_length == 0);
    CHECK(events.size() == 3);
}

TEST_CASE("Serial projection keeps boundaries across repeated windows", "[bound_reads][bolt]") {
    const char delimiter = GENERATE(',', '\t', '|');
    const std::string sep(1, delimiter);
    std::string bytes = "\xef\xbb\xbfid" + sep + "unused" + sep + "note\r\n";
    std::vector<std::string> expected;
    std::mt19937 random(912);
    for (size_t i = 0; i < 16384; ++i) {
        const std::string padding(i % 139, 'x');
        bytes += std::to_string(i) + sep + std::to_string(random()) + sep;
        if (i % 7) {
            bytes += "\"" + padding + "\"\"" + sep + "\n\xc3\xa9\"";
            expected.push_back(padding + "\"" + sep + "\n\xc3\xa9");
        } else expected.emplace_back();
        if (i != 16383) bytes += i % 3 ? "\r\n" : "\n";
    }
    CSVFormat format;
    CSVError config;
    REQUIRE(format.try_delimiter(delimiter, config));
    format.threading(false).header_row(0);
    REQUIRE(format.try_chunk_size(CSV_CHUNK_SIZE_FLOOR + 317, config));
    csv_test::for_reader_sources(bytes, format, [&](CSVReader& reader, CSVError& error) {
        size_t id = 0;
        csv::string_view text;
        auto binding = reader.try_bind_columns(error, column(2, text), column(0, id));
        REQUIRE_FALSE(error);
        for (size_t i = 0; i < expected.size(); ++i) {
            REQUIRE(reader.try_read_row(binding, error));
            REQUIRE(id == i);
            REQUIRE(text == expected[i]);
        }
        CHECK_FALSE(reader.try_read_row(binding, error));
        CHECK_FALSE(error);
        CHECK(text == expected.back());
        CHECK(reader.n_rows() == expected.size());
    });
}
