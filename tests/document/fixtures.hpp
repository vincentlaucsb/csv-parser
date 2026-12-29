#pragma once

#include "csv_indexed.hpp"
#include "../shared/binary_fixture.hpp"

#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace csv_test { namespace document {
    using csv_test::write_fixture;
    using Fields = std::vector<std::string>;
    using Values = std::vector<Fields>;

    inline Values values(const csv::IndexedCSV::Page& page) {
        Values rows;
        rows.reserve(page.size());
        for (const auto& row : page) rows.push_back(static_cast<Fields>(row));
        return rows;
    }

    inline Values values(csv::CSVReader& reader, csv::CSVError& error) {
        Values rows;
        csv::CSVRow row;
        while (reader.try_read_row(row, error)) rows.push_back(static_cast<Fields>(row));
        return rows;
    }

    inline void check_saved_rows(const FileGuard& saved, const csv::CSVFormat& format,
        const Values& expected) {
        csv::CSVError error;
        SECTION("Reopen the output as a mapped file") {
            auto reader = csv::CSVReader::try_open(saved.filename, error, format);
            REQUIRE(reader);
            CHECK(values(*reader, error) == expected);
            REQUIRE_FALSE(error);
        }
        SECTION("Reopen the output as a stream") {
            std::ifstream source(saved.filename, std::ios::binary);
            auto reader = csv::CSVReader::try_open(source, error, format);
            REQUIRE(reader);
            CHECK(values(*reader, error) == expected);
            REQUIRE_FALSE(error);
        }
    }

    inline std::string saved_bytes(const FileGuard& file) {
        std::ifstream in(file.filename, std::ios::binary);
        REQUIRE(in.good());
        return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    }
}}
