#include "fixtures.hpp"

#include <random>

using namespace csv;
using csv_test::bound_reads::for_bound_sources;

namespace {
    // Read the same bytes as ordinary rows. This also exercises the DFA
    // when the binding has a full, one-to-one permutation of the columns.
    void compare_strings(const std::string& input, const CSVFormat& format, bool permuted) {
        for_bound_sources(input, format, [&](CSVReader& reader, CSVError& error) {
            std::istringstream stream(input);
            auto reference = CSVReader::try_open(stream, error, format);
            REQUIRE(reference);
            std::string first, middle;
            csv::string_view last;
            auto binding = reader.try_bind_columns(error,
                column(permuted ? 1 : 0, first), column(permuted ? 0 : 1, middle), column(2, last));
            REQUIRE_FALSE(error);
            CSVRow row;
            while (reference->try_read_row(row, error)) {
                REQUIRE(reader.try_read_row(binding, error));
                REQUIRE(first == row.try_field(permuted ? 1 : 0, error).get_sv());
                REQUIRE(middle == row.try_field(permuted ? 0 : 1, error).get_sv());
                REQUIRE(last == row.try_field(2, error).get_sv());
            }
            REQUIRE_FALSE(error);
            CHECK_FALSE(reader.try_read_row(binding, error));
            CHECK_FALSE(error);
        });
    }
}

TEST_CASE("Dense strings agree with ordinary rows across dialects", "[bound_reads][dense]") {
    const char delimiter = GENERATE(',', ';', '|', '\t', '^');
    const bool permuted = GENERATE(false, true);
    CSVError error;
    CSVFormat format;
    REQUIRE(format.try_delimiter(delimiter, error));
    const char quote = delimiter == '^' ? '\'' : '"';
    REQUIRE(format.try_quote(quote, error));
    if (delimiter == ';') REQUIRE(format.try_trim({' '}, error));
    format.header_row(0).threading(false);

    std::string input = "a,b,c\r\n\n,,\r\"\",\"\",\"\"\n"
        "\"a\"\"\"\"b\",\"c,d\",\"e\r\nf\"\r\n"
        "\"a\rb\",\"c\nd\",\"e\"\"f\"\n"
        "  abc , \"def\" , g  \r\n"
        "\"a\"b\",plain,\"literal\"\"quote\"\n"
        "prefix\"x,unquoted,tail\r"
        "\"last\",end,\"unterminated";
    std::replace(input.begin(), input.end(), ',', delimiter);
    std::replace(input.begin(), input.end(), '"', quote);
    compare_strings(input, format, permuted);
}

TEST_CASE("Dense string reads preserve arbitrary bytes and quote runs", "[bound_reads][dense]") {
    const bool quoting = GENERATE(true, false);
    CSVFormat format;
    CSVError error;
    REQUIRE(format.try_delimiter(',', error));
    format.header_row(0).quote(quoting).threading(false);
    std::string input = "a,b,c\n";
    std::mt19937 random(230719);
    const std::string alphabet = std::string("abc,,,,\"\r\n") + '\0' + "\xff\xc3\xa9";
    for (size_t i = 0; i < 4096; ++i) {
        for (int col = 0; col < 3; ++col) {
            if (col) input += ',';
            const bool wrap = quoting && random() % 3 != 0;
            if (wrap) input += '"';
            const auto n = random() % 98;
            for (size_t j = 0; j < n; ++j) {
                const char ch = alphabet[random() % alphabet.size()];
                if (!wrap && (ch == ',' || ch == '\r' || ch == '\n' || (quoting && ch == '"')))
                    continue;
                if (wrap && ch == '"') input += '"';
                input += ch;
            }
            if (wrap) input += '"';
        }
        if (i != 4095) input += i % 2 ? "\r\n" : "\n";
    }
    compare_strings(input, format, false);
}

TEST_CASE("Dense quoted fields require complete lookahead", "[bound_reads][dense]") {
    const auto flags = internals::make_parse_flags(',', '"');
    const internals::simd::SentinelVecs sentinels;
    const std::string input = "\"left\"\"\"\"right\",";
    for (size_t n = 1; n <= input.size(); ++n) {
        internals::BoundStringScan scan{sentinels, flags, csv::string_view(input.data(), n), {}};
        internals::BoundCursor cursor{input.data(), input.data() + n, &scan};
        std::string value;
        CHECK(cursor.read(value) == (n == input.size()));
        if (n == input.size()) CHECK(value == "left\"\"right");
    }
}

TEST_CASE("Quote compaction writes exactly the decoded span", "[bound_reads][dense]") {
    const auto flags = internals::make_parse_flags(',', '"');
    const internals::simd::SentinelVecs sentinels;
    for (size_t n = 0; n <= 96; ++n) {
        // Cover short-string storage, both SIMD widths and the scalar
        // compactor with a run of pairs immediately before the close.
        const std::string prefix(n, 'a');
        const auto input = "\"" + prefix + std::string(7, '"') + ",";
        internals::BoundStringScan scan{sentinels, flags, input, {}};
        internals::BoundCursor cursor{input.data(), input.data() + input.size(), &scan};
        std::string value;
        REQUIRE(cursor.read(value));
        CHECK(value == prefix + "\"\"\"");
        CHECK(cursor.pos == input.data() + input.size() - 1);
        csv::string_view borrowed;
        cursor.pos = input.data();
        CHECK_FALSE(cursor.read(borrowed));
    }
}

TEST_CASE("A late conversion failure leaves quoted destinations intact", "[bound_reads][dense]") {
    CSVFormat format;
    CSVError setup;
    REQUIRE(format.try_delimiter(',', setup));
    format.header_row(0).threading(false);
    for_bound_sources("a,b,c\n\"old\",\"held\",1\n\"new\"\"x\",\"lost\",bad\n\"ok\",next,3\n",
        format, [](CSVReader& reader, CSVError& error) {
            std::string text;
            csv::string_view view;
            int number = 0;
            auto binding = reader.try_bind_columns(error, text, view, number);
            REQUIRE(reader.try_read_row(binding, error));
            const char* address = view.data();
            REQUIRE_FALSE(reader.try_read_row(binding, error));
            CHECK(error.code == CSVErrorCode::ConversionFailed);
            CHECK(error.message().find("Record 2, column 2") != std::string::npos);
            CHECK(text == "old");
            CHECK(view == "held");
            CHECK(view.data() == address);
            CHECK(number == 1);
            CHECK_FALSE(reader.try_read_row(binding, error));
            CHECK(error.code == CSVErrorCode::ConversionFailed);
            CHECK(view == "held");
        });
}

TEST_CASE("Dense fields resume after scalars and quotes at every lane", "[bound_reads][dense]") {
    CSVFormat format;
    CSVError setup;
    REQUIRE(format.try_delimiter(',', setup));
    format.header_row(0).threading(false);
    std::string input = "a,b,c,d,e\n";
    for (size_t i = 0; i < 128; ++i) {
        input += std::string(i, 'x') + ",123,\"a,b\nc\",end," + std::string(127 - i, 'y');
        if (i != 127) input += i % 2 ? "\n" : "\r\n";
    }
    for_bound_sources(input, format, [](CSVReader& reader, CSVError& error) {
        std::string left, quoted, tail;
        csv::string_view next;
        int number = 0;
        auto binding = reader.try_bind_columns(error, left, number, quoted, next, tail);
        for (size_t i = 0; i < 128; ++i) {
            REQUIRE(reader.try_read_row(binding, error));
            CHECK(left == std::string(i, 'x'));
            CHECK(number == 123);
            CHECK(quoted == "a,b\nc");
            CHECK(next == "end");
            CHECK(tail == std::string(127 - i, 'y'));
        }
        CHECK_FALSE(reader.try_read_row(binding, error));
        CHECK_FALSE(error);
    });
}

TEST_CASE("Dense strings restart safely across source and worker windows", "[bound_reads][dense]") {
    CSVFormat format;
    CSVError setup;
    REQUIRE(format.try_delimiter(',', setup));
    REQUIRE(format.try_chunk_size(internals::CSV_CHUNK_SIZE_DEFAULT, setup));
    format.header_row(0).threading(false);
#if CSV_ENABLE_THREADS
    const bool parallel = GENERATE(false, true);
    format.threading(parallel).speculative_parallel_threads(parallel ? 4 : 1)
        .speculative_parallel_min_bytes(0);
#endif
    // Put the 10 MB split between escaped quotes and keep another full
    // window of adjacent short strings after the multiline record.
    const size_t count = 500000;
    std::string input = "head,id,body,tail\n";
    size_t split = count, padding = 0;
    for (size_t i = 0; i < count; ++i) {
        input += "left," + std::to_string(i) + ",\"";
        if (split == count && input.size() > internals::CSV_CHUNK_SIZE_DEFAULT - 1024) {
            split = i;
            padding = internals::CSV_CHUNK_SIZE_DEFAULT - input.size() - 1;
            input.append(padding, 'x');
            input += "\"\"line\r\nbreak";
        } else {
            input += "middle,text";
        }
        input += "\",right-hand-side";
        if (i + 1 != count) input += "\r\n";
    }
    REQUIRE(split < count);
    for_bound_sources(input, format, [&](CSVReader& reader, CSVError& error) {
        std::string left, body;
        csv::string_view tail;
        size_t id = count;
        auto binding = reader.try_bind_columns(error, left, id, body, tail);
        const auto spanning = std::string(padding, 'x') + "\"line\r\nbreak";
        for (size_t i = 0; i < count; ++i) {
            if (!reader.try_read_row(binding, error) || id != i || left != "left" ||
                tail != "right-hand-side" || (i == split ? body != spanning : body != "middle,text")) {
                CAPTURE(i, id, split, left, body, tail, error.message());
                FAIL("Corrupt or missing dense row");
            }
        }
        CHECK_FALSE(reader.try_read_row(binding, error));
        CHECK_FALSE(error);
        CHECK(tail == "right-hand-side");
#if CSV_ENABLE_THREADS
        if (parallel) CHECK(reader.speculative_diagnostics().chunks > 0);
#endif
    });
}
