#include "fixtures.hpp"

using namespace csv;
using csv_test::bound_reads::for_bound_sources;

TEST_CASE("Large explicit slices preserve early decoded views", "[bound_reads][views][realized_quotes]") {
    CSVFormat format;
    CSVError setup;
    REQUIRE(format.try_delimiter(',', setup));
    REQUIRE(format.try_chunk_size(2 * internals::CSV_CHUNK_SIZE_DEFAULT, setup));
    format.header_row(0).threading(GENERATE(false, true)).speculative_parallel_threads(1);
    const std::string first = "1,\"a\"\"b\"";
    const std::string large(internals::CSV_CHUNK_SIZE_DEFAULT + 17, 'x');
    const std::string input = "id,note\n" + first + "\n2,\"" + large + "\"\"z\"\n3,\"e\"\"f\"";
    const bool bound = GENERATE(false, true);
    for_bound_sources(input, format, [&](CSVReader& reader, CSVError& error) {
        if (bound) {
            csv::string_view first_id, early, id, later;
            auto a = reader.try_bind_columns(error, first_id, early);
            REQUIRE_FALSE(error);
            auto b = reader.try_bind_columns(error, id, later);
            REQUIRE_FALSE(error);
            REQUIRE(reader.try_read_row(a, error));
            const auto address = early.data();
            REQUIRE(reader.try_read_row(b, error));
            CHECK(id == "2");
            CHECK(later.size() == large.size() + 2);
            CHECK(later.substr(large.size()) == "\"z");
            REQUIRE(reader.try_read_row(b, error));
            CHECK(id == "3");
            CHECK(first_id == "1");
            CHECK(later == "e\"f");
            CHECK(early.data() == address);
            CHECK(early == "a\"b");
        } else {
            CSVRow retained, tail;
            REQUIRE(reader.try_read_row(retained, error));
            const auto view = retained.try_field(1, error).get_sv();
            REQUIRE(reader.try_read_row(tail, error));
            CHECK(tail.try_field(1, error).get_sv().size() == large.size() + 2);
            REQUIRE(reader.try_read_row(tail, error));
            CHECK(tail.try_field(1, error).get_sv() == "e\"f");
            CHECK(view == "a\"b");
            CHECK(retained.raw_length() == first.size());
        }
        CHECK_FALSE(reader.try_has_next_row(error));
        CHECK_FALSE(error);
    });
}
