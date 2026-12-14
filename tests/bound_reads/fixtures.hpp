#pragma once

#include "../shared/explicit_error_helpers.hpp"
#include "../shared/non_seekable_stream.hpp"

namespace csv_test { namespace bound_reads {
    struct TypedNote {
        csv::string_view note;
        int quantity;
    };

    struct ChunkIdentity {
        int id;
        int quantity;
    };

    template<class Validate>
    void for_bound_sources(const std::string& content, const csv::CSVFormat& format, Validate validate) {
        csv::CSVError error;
        SECTION("Filename") {
            FileGuard file("tests/data/fake_data/bound_reads.csv");
            {
                std::ofstream out(file.filename, std::ios::binary);
                REQUIRE(out << content);
            }
            auto reader = csv::CSVReader::try_open(file.filename, error, format);
            REQUIRE(reader);
            REQUIRE_FALSE(error);
            validate(*reader, error);
        }
        SECTION("Non-seekable stream") {
            NonSeekableStream input(content);
            auto reader = csv::CSVReader::try_open(input, error, format);
            REQUIRE(reader);
            REQUIRE_FALSE(error);
            validate(*reader, error);
        }
    }
}}

template<>
struct csv::record_traits<csv_test::bound_reads::TypedNote> {
    template<class Bind>
    static void columns(Bind bind) {
        using csv_test::bound_reads::TypedNote;
        bind(csv::column("note", &TypedNote::note), csv::column("quantity", &TypedNote::quantity));
    }
};

template<>
struct csv::record_traits<csv_test::bound_reads::ChunkIdentity> {
    template<class Bind>
    static void columns(Bind bind) {
        using csv_test::bound_reads::ChunkIdentity;
        bind(csv::column("quantity", &ChunkIdentity::quantity), csv::column("id", &ChunkIdentity::id));
    }
};
