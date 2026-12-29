#pragma once

#include "../shared/explicit_error_helpers.hpp"
#include "../shared/reader_sources.hpp"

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
    void for_bound_sources(const std::string& content, const csv::CSVFormat& format, Validate&& validate) {
        // Keep the large binding matrices on one file and one forward-only stream.
        for_reader_sources(content, format, validate, ReaderSources::FileAndNonSeekable);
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
