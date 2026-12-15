#include <catch2/catch_all.hpp>

#include <fstream>
#include <sstream>
#include <vector>

#include "csv.hpp"
#include "shared/file_guard.hpp"
#include "shared/generated_file.hpp"

using namespace csv;

#ifndef __EMSCRIPTEN__
namespace {
    std::string make_crlf_split_csv(size_t chunk_size) {
        // Arrange bytes so row1 ends with '\r' at chunk boundary and '\n' in next chunk:
        // [ ... <chunk_size - 1> = '\r' ][ <chunk_size> = '\n' ]
        const size_t first_field_len = chunk_size - 3;

        std::string csv_text;
        csv_text.reserve(chunk_size + 64);
        csv_text.append(first_field_len, 'X');
        csv_text += ",B\r\n";
        csv_text += "C,D\r\n";
        return csv_text;
    }

    void validate_no_synthetic_row(CSVReader& reader, size_t expected_first_field_len) {
        std::vector<std::vector<std::string>> rows;
        REQUIRE_NOTHROW([
            &rows,
            &reader
        ]() {
            for (auto& row : reader) {
                rows.emplace_back(std::vector<std::string>(row));
            }
        }());

        // The parser should never synthesize an extra row in this split-CRLF case.
        REQUIRE(rows.size() >= 1);
        REQUIRE(rows.size() <= 2);
        REQUIRE(rows[0].size() == 2);

        REQUIRE(rows[0][0].size() == expected_first_field_len);
        REQUIRE(rows[0][1] == "B");

        if (rows.size() == 2) {
            REQUIRE(rows[1].size() == 2);
            REQUIRE(rows[1][0] == "C");
            REQUIRE(rows[1][1] == "D");
        }
    }
}

TEST_CASE("PR #271 - CRLF split does not emit synthetic row", "[pr_271][parser_edge_cases]") {
    const size_t chunk_size = internals::CSV_CHUNK_SIZE_FLOOR;
    const size_t expected_first_field_len = chunk_size - 3;

    CSVFormat format;
    format
        .no_header()
        .variable_columns(VariableColumnPolicy::KEEP)
        .chunk_size(chunk_size);

    SECTION("stream path") {
        std::stringstream ss(make_crlf_split_csv(chunk_size));
        CSVReader reader(ss, format);
        validate_no_synthetic_row(reader, expected_first_field_len);
    }

    SECTION("mmap path") {
        FileGuard cleanup("./tests/data/tmp_issue_271_crlf_split.csv");
        {
            std::ofstream out(cleanup.filename, std::ios::binary);
            out << make_crlf_split_csv(chunk_size);
        }

        CSVReader reader(cleanup.filename, format);
        validate_no_synthetic_row(reader, expected_first_field_len);
    }
}

TEST_CASE("Ordinary field runs stop at the next separator or EOF",
    "[parser_edge_cases][first_byte]") {
    const auto length = GENERATE(1, 15, 16, 17, 31, 32, 33);
    const auto quoted = GENERATE(false, true);
    const std::string first(length, 'x');
    const std::string raw = first + "|a||b";
    const std::string last = quoted ? " c |~d~~e\nf~|g|h" : " c |\"|g|h";
    // Include a single short record with no terminator for the scalar tail.
    const auto short_input = GENERATE(false, true);
    const std::string input = short_input ? raw : raw + "\r\n" + last;
    CSVFormat format;
    format.no_header().delimiter('|').trim({ ' ' }).threading(false);
    if (quoted) format.quote('~');
    else format.quote(false);

    auto verify = [&](CSVReader& reader) {
        CSVRow row;
        REQUIRE(reader.read_row(row));
        CHECK(row.byte_offset() == 0);
        CHECK(row.raw_length() == raw.size());
        REQUIRE(row.size() == 4);
        CHECK(row[0].get_sv().size() == static_cast<size_t>(length));
        CHECK(row[0].get_sv() == first);
        CHECK(row[1] == "a");
        CHECK(row[2].get_sv().size() == 0);
        CHECK(row[3] == "b");
        if (!short_input) {
            REQUIRE(reader.read_row(row));
            CHECK(row.byte_offset() == raw.size() + 2);
            CHECK(row.raw_length() == last.size());
            REQUIRE(row.size() == 4);
            CHECK(row[0] == "c");
            CHECK(row[1] == (quoted ? "d~e\nf" : "\""));
            CHECK(row[2] == "g");
            CHECK(row[3] == "h");
        }
        CHECK_FALSE(reader.read_row(row));
    };
    SECTION("stream") {
        std::istringstream source(input);
        CSVReader reader(source, format);
        verify(reader);
    }
    SECTION("mmap") {
        FileGuard file("./tests/data/tmp_first_byte.csv");
        { std::ofstream out(file.filename, std::ios::binary); out << input; }
        CSVReader reader(file.filename, format);
        verify(reader);
    }
}

TEST_CASE("Bound reads keep quote state across SIMD blocks and source windows",
    "[parser_edge_cases][simd]") {
    static csv_test::GeneratedFile fixture("simd_custom_quotes.csv");
    const auto& path = fixture.path([](std::ostream& out) {
        out << "id|note|value\r\n";
        for (size_t i = 0; i < 500000; ++i) {
            // Vary where the embedded separator, CRLF and doubled quote land.
            out << i << "|~" << std::string(i % 32, 'x')
                << "|first\r\nsecond~~tail~|" << i + 1000000 << "\r\n";
        }
    });
    CSVFormat format;
    format.delimiter('|').quote('~').header_row(0).threading(false)
        .chunk_size(internals::CSV_CHUNK_SIZE_FLOOR);
    auto verify = [](CSVReader& reader) {
        size_t id = 0, value = 0, count = 0;
        std::string note;
        auto binding = reader.bind_columns(id, note, value);
        while (reader.read_row(binding)) {
            if (id != count || value != count + 1000000 ||
                note != std::string(count % 32, 'x') + "|first\r\nsecond~tail") {
                CAPTURE(count, id, note, value);
                FAIL("A delimiter or quote was skipped at a block boundary");
            }
            ++count;
        }
        CHECK(count == 500000);
    };
    SECTION("Memory-mapped file") {
        CSVReader reader(path, format);
        verify(reader);
    }
    SECTION("File stream") {
        std::ifstream input(path, std::ios::binary);
        CSVReader reader(input, format);
        verify(reader);
    }
}
#endif
