#pragma once

#include "file_guard.hpp"
#include <catch2/catch_all.hpp>
#include <fstream>
#include <limits>
#include <string>

namespace csv_test {
    inline void write_fixture(const FileGuard& file, const std::string& bytes) {
        CAPTURE(file.filename, bytes.size());
        REQUIRE(bytes.size() <= static_cast<size_t>((std::numeric_limits<std::streamsize>::max)()));
        std::ofstream out(file.filename, std::ios::binary);
        REQUIRE(out.is_open());
        REQUIRE(out.write(bytes.data(), static_cast<std::streamsize>(bytes.size())));
        out.close();
        REQUIRE(out.good());
    }
}
