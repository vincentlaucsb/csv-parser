#include <catch2/catch_all.hpp>
#include "csv.hpp"
#include "shared/file_guard.hpp"

#include <sstream>
#include <string>
#include <vector>

#if !defined(__EMSCRIPTEN__)
#include <fstream>
#endif

using namespace csv;

namespace {
#if !defined(__EMSCRIPTEN__)
    void write_file(const std::string& filename, const std::string& content) {
        std::ofstream out(filename, std::ios::binary);
        out << content;
    }
#endif

    std::vector<size_t> row_offsets(CSVReader& reader) {
        std::vector<size_t> offsets;
        for (auto& row : reader) {
            offsets.push_back(row.byte_offset());
        }
        return offsets;
    }
}

TEST_CASE("CSVRow byte_offset reports source offsets", "[csv_row][offsets]") {
#if !defined(__EMSCRIPTEN__)
    SECTION("mmap LF rows") {
        FileGuard cleanup("./tests/data/tmp_row_offsets_lf.csv");
        write_file(cleanup.filename, "a,b\n1,2\n3,4\n");

        CSVFormat format;
        format.header_row(0);
        CSVReader reader(cleanup.filename, format);

        REQUIRE(row_offsets(reader) == std::vector<size_t>{ 4, 8 });
    }

    SECTION("mmap CRLF rows") {
        FileGuard cleanup("./tests/data/tmp_row_offsets_crlf.csv");
        write_file(cleanup.filename, "a,b\r\n1,2\r\n3,4\r\n");

        CSVFormat format;
        format.header_row(0);
        CSVReader reader(cleanup.filename, format);

        REQUIRE(row_offsets(reader) == std::vector<size_t>{ 5, 10 });
    }

    SECTION("mmap quoted multiline rows") {
        FileGuard cleanup("./tests/data/tmp_row_offsets_multiline.csv");
        write_file(cleanup.filename, "a,b\n\"x\ny\",2\nz,3\n");

        CSVFormat format;
        format.header_row(0);
        CSVReader reader(cleanup.filename, format);

        REQUIRE(row_offsets(reader) == std::vector<size_t>{ 4, 12 });
    }
#endif

    SECTION("stream rows") {
        std::stringstream input("a,b\n1,2\n3,4\n");
        CSVFormat format;
        format.header_row(0);
        CSVReader reader(input, format);

        REQUIRE(row_offsets(reader) == std::vector<size_t>{ 4, 8 });
    }

    SECTION("default row") {
        CSVRow row;
        REQUIRE(row.byte_offset() == 0);
    }
}

#if CSV_ENABLE_THREADS
TEST_CASE("CSVRow byte_offset survives speculative chunk repair", "[csv_row][offsets][speculative]") {
    const size_t window_size = internals::CSV_CHUNK_SIZE_FLOOR;
    const size_t row_count = 500000;
    const std::string filler = "ordinary checkpoint padding";
    const size_t row_size = 7 + filler.size() + 2;
    const size_t split_row = (internals::CSV_HEAD_PREVIEW_SIZE + window_size / 4) / row_size;
    const size_t split_offset = split_row * row_size;
    const size_t after_offset = split_offset + window_size;
    const size_t first_id = 1000000;
    const std::string split_prefix = std::to_string(first_id + split_row) + ",\"";
    const std::string split_suffix = "\"\r\n";
    std::string note = "alpha\n" + std::string(window_size / 2, 'x') + "\nlooks,like a row\nomega\n";
    note.resize(window_size - split_prefix.size() - split_suffix.size(), 'z');

    // The row fills the budget on its retry, so it spans multiple worker slices
    // and completes only when reloaded from its original record offset.
    std::string content;
    content.reserve(row_count * row_size + window_size);
    for (size_t i = 0; i < row_count; ++i) {
        if (i == split_row) content += split_prefix + note + split_suffix;
        else content += std::to_string(first_id + i) + ',' + filler + '\n';
    }

    CSVFormat format;
    format.no_header()
        .delimiter(',')
        .chunk_size(window_size)
        .speculative_parallel_min_bytes(1)
        .speculative_parallel_threads(2);

    const auto validate = [&](CSVReader& reader) {
        REQUIRE(reader.parse_worker_count() == 2);
        size_t index = 0;
        for (auto& row : reader) {
            if (row.size() != 2 || row[0].get<size_t>() != first_id + index) {
                CAPTURE(index);
                FAIL("Rows must remain in order across the repaired record");
            }
            if (index == split_row) {
                CHECK(row.byte_offset() == split_offset);
                CHECK(row[1].get_sv() == note);
            } else if (index == split_row + 1) {
                CHECK(row.byte_offset() == after_offset);
                CHECK(row[1].get_sv() == filler);
            }
            ++index;
        }
        CHECK(index == row_count);
        CHECK(reader.speculative_diagnostics().validation_repairs > 0);
    };

#if !defined(__EMSCRIPTEN__)
    SECTION("Memory-mapped file") {
        FileGuard cleanup("./tests/data/tmp_row_offsets_speculative.csv");
        write_file(cleanup.filename, content);
        CSVReader reader(cleanup.filename, format);
        validate(reader);
    }
#endif
    SECTION("Stream") {
        std::istringstream input(std::move(content));
        CSVReader reader(input, format);
        validate(reader);
    }
}
#endif
