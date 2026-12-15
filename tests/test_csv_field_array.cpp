#include <catch2/catch_all.hpp>
#include <future>
#include <utility>

#include "csv.hpp"
#include "internal/memory/field_scalar_list.hpp"

using namespace csv;
using namespace csv::internals;

TEST_CASE("CSVFieldScalarList keeps scalar values stable across block growth", "[test_scalar_list]") {
    memory::CSVFieldScalarList scalars(3);

    for (size_t i = 0; i < 100; ++i) {
        CSVFieldScalar scalar;
        scalar.type = DataType::CSV_INT64;
        scalar.integer = static_cast<std::int64_t>(i * 10);
        scalars.emplace_back(scalar);

        REQUIRE(scalars.size() == i + 1);
        REQUIRE(scalars[i].type == DataType::CSV_INT64);
        REQUIRE(scalars[i].integer == static_cast<std::int64_t>(i * 10));
    }

    for (size_t i = 0; i < 100; ++i) {
        REQUIRE(scalars[i].type == DataType::CSV_INT64);
        REQUIRE(scalars[i].integer == static_cast<std::int64_t>(i * 10));
    }
}
