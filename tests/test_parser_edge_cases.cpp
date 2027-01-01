#include <catch2/catch_all.hpp>

#include <fstream>
#include <sstream>
#include <vector>

#include "csv.hpp"
#include "shared/file_guard.hpp"
#include "shared/generated_file.hpp"
#include "shared/reader_sources.hpp"

using namespace csv;

#ifndef __EMSCRIPTEN__
namespace {
    // Extend the first field so the first byte of marker_and_tail
    // lands at the requested zero-based byte offset in the source.
    struct BoundaryInput {
        BoundaryInput(size_t offset, const std::string& before, const std::string& marker_and_tail) {
            REQUIRE(offset >= before.size());
            padding.assign(offset - before.size(), 'X');
            bytes = padding + before + marker_and_tail;
        }

        void check_rows(const std::vector<std::vector<std::string>>& expected) const {
            CSVFormat format;
            format.no_header().delimiter(',').variable_columns(VariableColumnPolicy::KEEP)
                .chunk_size(internals::CSV_CHUNK_SIZE_FLOOR).speculative_parallel_threads(1);
            csv_test::for_reader_sources(bytes, format, [&](CSVReader& reader, CSVError& error) {
                CSVRow row;
                for (const auto& fields : expected) {
                    REQUIRE(reader.try_read_row(row, error));
                    CHECK(static_cast<std::vector<std::string>>(row) == fields);
                }
                CHECK_FALSE(reader.try_read_row(row, error));
                CHECK_FALSE(error);
            });
        }

        std::string padding;
        std::string bytes;
    };
}

TEST_CASE("PR #271 - CRLF split does not emit synthetic row", "[pr_271][parser_edge_cases]") {
    // The first window ends with CR. The LF must not produce an empty
    // record, and the next real record must survive the split.
    const BoundaryInput input(internals::CSV_CHUNK_SIZE_FLOOR - 1, ",B", "\r\nC,D\r\n");
    input.check_rows({{input.padding, "B"}, {"C", "D"}});
}

TEST_CASE("Adjacent window splits preserve separators and escaped quotes",
    "[parser_edge_cases][chunk_boundary]") {
    const size_t boundary = internals::CSV_CHUNK_SIZE_FLOOR;
    const auto offset = GENERATE_COPY(boundary - 1, boundary, boundary + 1);
    CAPTURE(offset);
    // The first record extends past the file preview. Each source must
    // retry or fill the full window before reaching the second record.
    SECTION("Carriage return followed by line feed") {
        const BoundaryInput input(offset, ",B\r\nC,D", "\r\nE,F");
        input.check_rows({{input.padding, "B"}, {"C", "D"}, {"E", "F"}});
    }
    SECTION("A blank row after CRLF keeps its own LF") {
        const BoundaryInput input(offset, ",B\r\nC,D", "\r\n\nE,F");
        input.check_rows({{input.padding, "B"}, {"C", "D"}, {}, {"E", "F"}});
    }
    SECTION("Doubled quote inside a quoted field") {
        const BoundaryInput input(offset, ",B\r\nC,\"left", "\"\"right\"\r\nE,F");
        input.check_rows({{input.padding, "B"}, {"C", "left\"right"}, {"E", "F"}});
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
