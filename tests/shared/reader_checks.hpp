#pragma once

#include <catch2/catch_all.hpp>
#include "csv.hpp"

namespace csv_test {
    enum class ParsePath { Local, Speculative };

    // A reader can have several workers available while its windows
    // are still too small to split. Check what has run so far.
    inline void check_reader_path(const csv::CSVReader& reader, size_t workers, ParsePath path) {
        CHECK(reader.parse_worker_count() == workers);
        const size_t chunks = reader.speculative_diagnostics().chunks;
        if (path == ParsePath::Speculative) CHECK(chunks >= 2);
        else CHECK(chunks == 0);
    }
}
