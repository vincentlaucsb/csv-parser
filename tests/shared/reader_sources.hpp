#pragma once

#include "binary_fixture.hpp"
#include "non_seekable_stream.hpp"
#include "csv.hpp"
#include <memory>
#include <sstream>

namespace csv_test {
    enum class ReaderSources { All, FileAndNonSeekable };

    template<class Validate>
    void for_reader_sources(const std::string& content, const csv::CSVFormat& format,
        Validate&& validate, ReaderSources sources = ReaderSources::All) {
        csv::CSVError error;
        const auto check = [&](std::unique_ptr<csv::CSVReader> reader) {
            INFO(error.message());
            REQUIRE(reader);
            REQUIRE_FALSE(error);
            validate(*reader, error);
        };

#if !defined(__EMSCRIPTEN__)
        SECTION("Filename") {
            // These cases all run in csv_test. Other suites can run in parallel.
            FileGuard file("tests/data/fake_data/csv_test_reader_sources.csv");
            write_fixture(file, content);
            check(csv::CSVReader::try_open(file.filename, error, format));
        }
#endif
        if (sources == ReaderSources::All) {
            SECTION("Seekable stream") {
                std::istringstream input(content);
                check(csv::CSVReader::try_open(input, error, format));
            }
        }
        SECTION("Non-seekable stream") {
            NonSeekableStream input(content);
            check(csv::CSVReader::try_open(input, error, format));
        }
    }
}
