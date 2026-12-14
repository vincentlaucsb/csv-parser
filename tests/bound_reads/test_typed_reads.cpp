#include "fixtures.hpp"
#include "internal/parser/mmap.hpp"
#include "internal/parser/stream.hpp"

#include <deque>
#include <limits>
#include <memory>

using namespace csv;
using namespace csv_test::bound_reads;

namespace {
    //! [Typed trade declaration]
    struct TypedTrade {
        std::string symbol;
        int quantity;
        double price;
    };
    //! [Typed trade declaration]

    struct ChunkTrade {
        std::string symbol;
        int quantity;
        std::string unmapped = "default metadata for each trade";
    };

    struct UnmappedTrade { int id; };

    struct NonmovableTrade {
        explicit NonmovableTrade(int quantity) : quantity(quantity) {}
        NonmovableTrade(const NonmovableTrade&) = delete;
        NonmovableTrade(NonmovableTrade&&) = delete;

        std::string symbol;
        int quantity;
    };

    // The vector declares a copy constructor, but copying its unique_ptrs is ill-formed.
    struct TradeWithNotes : TypedTrade {
        ~TradeWithNotes() {}
        std::vector<std::unique_ptr<int>> notes;
    };

#ifdef CSV_HAS_REFLECTION
    struct ReflectedTypedTrade {
        std::string symbol;
        int quantity;
        double price;
    };
#endif
}

//! [Typed trade column mapping]
template<>
struct csv::record_traits<TypedTrade> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("ticker", &TypedTrade::symbol),
            csv::column("price", &TypedTrade::price),
            csv::column(2, &TypedTrade::quantity));
    }
};
//! [Typed trade column mapping]

template<>
struct csv::record_traits<TradeWithNotes> : csv::record_traits<TypedTrade> {};

template<>
struct csv::record_traits<ChunkTrade> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("ticker", &ChunkTrade::symbol), csv::column(2, &ChunkTrade::quantity));
    }
};

// A conditional user-provided mapping can finish without selecting any columns.
template<>
struct csv::record_traits<UnmappedTrade> {
    template<class Bind>
    static void columns(Bind) {}
};

template<>
struct csv::record_traits<NonmovableTrade> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("ticker", &NonmovableTrade::symbol), csv::column(2, &NonmovableTrade::quantity));
    }
};

namespace {
    const char typed_trade_input[] = "price,ticker,quantity,symbol\n"
        "8.75,\"explicit \"\"first\"\" symbol\",12,reflected first symbol\n"
        "16.25,explicit second symbol,30,reflected second symbol\n";

    template<class Record>
    void check_trade(const Record& record, const char* symbol, int quantity, double price) {
        CHECK(record.symbol == symbol);
        CHECK(record.quantity == quantity);
        CHECK(record.price == price);
    }

    template<class Record>
    void check_owning_typed_reads(const char* first_symbol, const char* second_symbol) {
        CSVFormat format;
        format.threading(false);
        Record first{};
        Record second{};
        for_bound_sources(typed_trade_input, format, [&](CSVReader& reader, CSVError& error) {
            REQUIRE(reader.try_read_row(first, error));
            CHECK_FALSE(error);
#if CSV_EXCEPTIONS_ENABLED
            REQUIRE(reader.read_row(second));
#else
            REQUIRE(reader.try_read_row(second, error));
            CHECK_FALSE(error);
#endif
            error = CSVError(CSVErrorCode::InvalidArgument, "previous failure");
            CHECK_FALSE(reader.try_read_row(second, error));
            CHECK_FALSE(error);
            CHECK(reader.n_rows() == 2);
        });
        // The reader and source have already been destroyed.
        check_trade(first, first_symbol, 12, 8.75);
        check_trade(second, second_symbol, 30, 16.25);
    }

#if CSV_EXCEPTIONS_ENABLED
    template<class Container>
    void check_typed_container(const char* first_symbol, const char* second_symbol) {
        Container trades;
        for_bound_sources(typed_trade_input, CSVFormat(), [&](CSVReader& reader, CSVError&) {
            auto rows = reader.rows<typename Container::value_type>();
            trades = Container(rows.begin(), rows.end());
        });
        REQUIRE(trades.size() == 2);
        check_trade(trades[0], first_symbol, 12, 8.75);
        check_trade(trades[1], second_symbol, 30, 16.25);
    }

    template<class Record>
    void check_typed_ranges(const char* first_symbol, const char* second_symbol) {
        SECTION("Construct a vector directly after lookahead") {
            for_bound_sources(typed_trade_input, CSVFormat(), [&](CSVReader& reader, CSVError&) {
                REQUIRE(reader.has_next_row());
                std::vector<Record> trades(reader);
                REQUIRE(trades.size() == 2);
                check_trade(trades[0], first_symbol, 12, 8.75);
                check_trade(trades[1], second_symbol, 30, 16.25);
                CHECK(reader.n_rows() == 2);
                CHECK(std::vector<Record>(reader).empty());
            });
        }
        SECTION("std::vector") {
            check_typed_container<std::vector<Record>>(first_symbol, second_symbol);
        }
        SECTION("std::deque") {
            check_typed_container<std::deque<Record>>(first_symbol, second_symbol);
        }
        SECTION("Postincrement retains the current value") {
            for_bound_sources(typed_trade_input, CSVFormat(), [&](CSVReader& reader, CSVError& error) {
                auto rows = reader.rows<Record>();
                auto it = rows.begin();
                REQUIRE(it != rows.end());
                const auto first = it++;
                REQUIRE(it != rows.end());
                check_trade(*it, second_symbol, 30, 16.25);
                check_trade(*first, first_symbol, 12, 8.75);
                ++it;
                CHECK(it == rows.end());
                CSVRow ordinary;
                CHECK_FALSE(reader.try_read_row(ordinary, error));
                CHECK_FALSE(error);
            });
        }
    }
#endif
}

TEST_CASE("Typed traits read owning values from reordered columns", "[typed_reads]") {
    check_owning_typed_reads<TypedTrade>("explicit \"first\" symbol", "explicit second symbol");
}

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("Typed traits support single-pass container construction", "[typed_reads]") {
    check_typed_ranges<TypedTrade>("explicit \"first\" symbol", "explicit second symbol");
}

TEST_CASE("Explicit vector construction consumes only the remaining records", "[typed_reads][typed_vector]") {
    using Trades = std::vector<TypedTrade>;
    static_assert(std::is_constructible<Trades, CSVReader&>::value, "Accept a named reader");
    static_assert(std::is_constructible<Trades, CSVReader&&>::value, "Accept a temporary reader");
    static_assert(!std::is_constructible<Trades, const CSVReader&>::value, "Reading consumes input");
    static_assert(!std::is_convertible<CSVReader&, Trades>::value, "Collection must be explicit");
    static_assert(!std::is_convertible<CSVReader&&, Trades>::value, "Collection must be explicit");
    static_assert(!std::is_constructible<std::vector<int>, CSVReader&>::value, "Require a record mapping");
    static_assert(!std::is_constructible<std::vector<NonmovableTrade>, CSVReader&>::value,
        "Records must support vector growth");

    for_bound_sources(typed_trade_input, CSVFormat(), [](CSVReader& reader, CSVError&) {
        TypedTrade first{};
        REQUIRE(reader.read_row(first));
        //! [Typed vector construction]
        std::vector<TypedTrade> trades(reader);
        //! [Typed vector construction]
        REQUIRE(trades.size() == 1);
        check_trade(trades.front(), "explicit second symbol", 30, 16.25);
        CHECK(reader.n_rows() == 2);
        CHECK_FALSE(reader.has_next_row());
    });
}

namespace {
    template<class Row>
    std::vector<Row> collect_vector_fixture(const std::string& filename, const CSVFormat& format) {
        std::vector<Row> rows;
        SECTION("Filename") {
            rows = std::vector<Row>(CSVReader{filename, format});
        }
        SECTION("File stream") {
            std::ifstream input(filename, std::ios::binary);
            rows = std::vector<Row>(CSVReader{input, format});
        }
        return rows;
    }
}

TEST_CASE("Direct vector construction grows past an underestimate across source windows",
    "[typed_reads][typed_vector]") {
    static csv_test::GeneratedFile fixture("typed_vector.csv");
    const auto& filename = fixture.path([](std::ostream& out) {
        out << "id|note|quantity\n";
        for (size_t i = 0; i < csv_test::explicit_errors::large_row_count; ++i) {
            // The preview contains longer records, including quoted newlines and delimiters.
            out << i << (i < 20000 ? "|\"first line\nquoted \"\"symbol\"\"|tail\"|" : "|short|")
                << i + 1000000 << '\n';
        }
    });
    const bool guess = GENERATE(false, true);
    auto format = guess ? CSVFormat::guess_csv() : CSVFormat();
    if (!guess) format.delimiter('|').header_row(0);
#if CSV_ENABLE_THREADS
    const bool threaded = GENERATE(false, true);
    format.threading(threaded).speculative_parallel_threads(2).speculative_parallel_min_bytes(1);
    format.chunk_size(internals::CSV_CHUNK_SIZE_DEFAULT);
#endif
    SECTION("Retained CSVRow storage outlives the reader and stream") {
        auto rows = collect_vector_fixture<CSVRow>(filename, format);
        REQUIRE(rows.size() == csv_test::explicit_errors::large_row_count);
        CHECK(rows.front()["note"].get<std::string>() == "first line\nquoted \"symbol\"|tail");
        CHECK(rows.back()["note"].get<std::string>() == "short");
        for (size_t i = 0; i < rows.size(); ++i) {
            if (rows[i][0].get<size_t>() != i || rows[i][2].get<size_t>() != i + 1000000) {
                CAPTURE(i);
                FAIL("Retained fields lost input order");
            }
        }
    }
    SECTION("Mapped records") {
        const auto rows = collect_vector_fixture<ChunkIdentity>(filename, format);
        REQUIRE(rows.size() == csv_test::explicit_errors::large_row_count);
        int next = 0;
        for (const auto& row : rows) {
            if (row.id != next || row.quantity != next + 1000000) {
                CAPTURE(next, row.id, row.quantity);
                FAIL("Vector construction lost input order");
            }
            ++next;
        }
    }
}

TEST_CASE("An ordinary vector resumes after a mapped row and lookahead", "[typed_vector][read_chunk]") {
    static_assert(!std::is_convertible<CSVReader&, std::vector<CSVRow>>::value, "Collection must be explicit");
    for_bound_sources(typed_trade_input, CSVFormat(), [](CSVReader& reader, CSVError&) {
        TypedTrade first{};
        REQUIRE(reader.read_row(first));
        REQUIRE(reader.has_next_row());
        //! [CSVRow vector construction]
        std::vector<csv::CSVRow> rows(reader);
        //! [CSVRow vector construction]
        REQUIRE(rows.size() == 1);
        CHECK(rows.front()["ticker"].get<std::string>() == "explicit second symbol");
        CHECK(reader.n_rows() == 2);
        CHECK(std::vector<CSVRow>(reader).empty());
    });
}
#else
static_assert(!std::is_constructible<std::vector<CSVRow>, CSVReader&>::value,
    "Use try_read_chunk when exceptions are disabled");
static_assert(!std::is_constructible<std::vector<TypedTrade>, CSVReader&>::value,
    "Use try_read_chunk when exceptions are disabled");
#endif

#ifdef CSV_HAS_REFLECTION
TEST_CASE("Reflected typed reads resolve reordered public members by name", "[typed_reads][reflection]") {
    check_owning_typed_reads<ReflectedTypedTrade>("reflected first symbol", "reflected second symbol");
}

TEST_CASE("Reflected typed chunks resolve reordered public members by name",
    "[typed_reads][typed_chunks][reflection]") {
    std::vector<ReflectedTypedTrade> trades;
    for_bound_sources(typed_trade_input, CSVFormat(), [&](CSVReader& reader, CSVError& error) {
        REQUIRE(reader.try_read_chunk(trades, 3, error));
        REQUIRE_FALSE(error);
        CHECK(reader.n_rows() == 2);
    });
    REQUIRE(trades.size() == 2);
    check_trade(trades[0], "reflected first symbol", 12, 8.75);
    check_trade(trades[1], "reflected second symbol", 30, 16.25);
}

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("Reflected typed reads support single-pass container construction", "[typed_reads][reflection]") {
    check_typed_ranges<ReflectedTypedTrade>("reflected first symbol", "reflected second symbol");
}
#endif
#endif

TEST_CASE("Typed and ordinary reads share the reader cursor", "[typed_reads]") {
    for_bound_sources("price,ticker,quantity,symbol\n"
        "8.75,first,12,ignored\n16.25,ordinary,30,ignored\n32.5,last,40,ignored\n", CSVFormat(),
        [](CSVReader& reader, CSVError& error) {
            TypedTrade first{};
            REQUIRE(reader.try_read_row(first, error));
            check_trade(first, "first", 12, 8.75);

            REQUIRE(reader.try_has_next_row(error));
            CHECK(reader.n_rows() == 1);
            CSVRow ordinary;
            REQUIRE(reader.try_read_row(ordinary, error));
            CHECK(ordinary.try_field("ticker", error).get_sv() == "ordinary");

            TypedTrade last{};
            REQUIRE(reader.try_read_row(last, error));
            check_trade(last, "last", 40, 32.5);
            CHECK(reader.n_rows() == 3);
        });
}

TEST_CASE("Typed row bindings accept a caller-owned nonmovable record", "[typed_reads]") {
    for_bound_sources(typed_trade_input, CSVFormat(), [](CSVReader& reader, CSVError& error) {
        NonmovableTrade trade(-1);
        REQUIRE(reader.try_read_row(trade, error));
        REQUIRE_FALSE(error);
        CHECK(trade.symbol == "explicit \"first\" symbol");
        CHECK(trade.quantity == 12);

        TradeWithNotes next{};
        next.notes.emplace_back(new int(7));
        REQUIRE(reader.try_read_row(next, error));
        REQUIRE_FALSE(error);
        CHECK(next.symbol == "explicit second symbol");
        CHECK(next.quantity == 30);
        CHECK(*next.notes.front() == 7);
    });
}

TEST_CASE("A failed typed conversion leaves the entire record intact", "[typed_reads][explicit_errors]") {
    for_bound_sources("price,ticker,quantity\n8.75,committed,12\n16.25,replacement,invalid\n",
        CSVFormat(), [](CSVReader& reader, CSVError& error) {
            TypedTrade trade{};
            REQUIRE(reader.try_read_row(trade, error));
            REQUIRE_FALSE(reader.try_read_row(trade, error));
            CHECK(error.code == CSVErrorCode::ConversionFailed);
            CHECK(error.message().find("Record 2, column 2") != std::string::npos);
            CHECK(reader.n_rows() == 1);
            check_trade(trade, "committed", 12, 8.75);

            CSVRow ordinary;
            CHECK_FALSE(reader.try_read_row(ordinary, error));
            CHECK(error.code == CSVErrorCode::ConversionFailed);
        });
}

TEST_CASE("A failed typed read preserves views through a reader move", "[typed_reads][explicit_errors]") {
    CSVFormat format;
    format.threading(false);
    for_bound_sources("note,quantity\n\"a\"\"b\",27\nreplacement,invalid\n", format,
        [](CSVReader& reader, CSVError& error) {
            TypedNote record{};
            REQUIRE(reader.try_read_row(record, error));
            REQUIRE(record.note == "a\"b");
            const auto published = record.note;

            CSVReader moved(std::move(reader));
            REQUIRE(published == "a\"b");
            REQUIRE_FALSE(moved.try_read_row(record, error));
            CHECK(error.code == CSVErrorCode::ConversionFailed);
            CHECK(record.quantity == 27);
            CHECK(record.note == "a\"b");
            CHECK(published == "a\"b");
        });
}

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("Typed postincrement preserves borrowed text", "[typed_reads]") {
    const std::string first_long(128, 'a');
    const std::string last_long(128, 'z');
    for_bound_sources("note,quantity\none,12\ntwo,24\nordinary,36\n" +
        first_long + ",48\n" + last_long + ",60\n", CSVFormat(),
        [&](CSVReader& reader, CSVError& error) {
            auto rows = reader.rows<TypedNote>();
            auto it = rows.begin();
            REQUIRE(it != rows.end());
            CHECK((*it++).note == "one");
            REQUIRE(it != rows.end());
            CHECK(it->note == "two");

            CSVRow ordinary;
            REQUIRE(reader.try_read_row(ordinary, error));
            CHECK(ordinary.try_field("note", error).get_sv() == "ordinary");
            const auto second = it++;
            CHECK(second->note == "two");
            REQUIRE(it != rows.end());
            CHECK(it->note == first_long);

            const auto previous = it++;
            REQUIRE(it != rows.end());
            CHECK(previous->note == first_long);
            auto last = it++;
            CHECK(it == rows.end());
            CHECK(last->note == last_long);

            CSVReader moved(std::move(reader));
            TypedNote after_eof{};
            CHECK_FALSE(moved.try_read_row(after_eof, error));
            CHECK_FALSE(error);
            CHECK(previous->note == first_long);
            CHECK(last->note == last_long);
        });
}

TEST_CASE("Failed typed postincrement preserves borrowed text", "[typed_reads]") {
    for_bound_sources("note,quantity\nkept,12\nreplacement,invalid\n", CSVFormat(),
        [](CSVReader& reader, CSVError&) {
            auto rows = reader.rows<TypedNote>();
            auto it = rows.begin();
            REQUIRE(it != rows.end());
            const auto view = it->note;
            REQUIRE_THROWS_AS(it++, std::runtime_error);
            CHECK(it->note == "kept");
            CHECK(it->quantity == 12);
            CHECK(view == "kept");
        });
}

TEST_CASE("Typed iteration throws on malformed data instead of ending early", "[typed_reads]") {
    for_bound_sources("price,ticker,quantity\n8.75,first,12\n16.25,second,invalid\n", CSVFormat(),
        [](CSVReader& reader, CSVError& error) {
            auto rows = reader.rows<TypedTrade>();
            auto it = rows.begin();
            REQUIRE(it != rows.end());
            check_trade(*it, "first", 12, 8.75);
            REQUIRE_THROWS_AS(++it, std::runtime_error);

            CSVRow ordinary;
            CHECK_FALSE(reader.try_read_row(ordinary, error));
            CHECK(error.code == CSVErrorCode::ConversionFailed);
        });
}

TEST_CASE("Vector construction propagates conversion errors after the accepted prefix",
    "[typed_reads][typed_vector]") {
    for_bound_sources("price,ticker,quantity\n8.75,first,12\n16.25,second,invalid\n", CSVFormat(),
        [](CSVReader& reader, CSVError& error) {
            REQUIRE_THROWS_AS(std::vector<TypedTrade>(reader), std::runtime_error);
            CHECK(reader.n_rows() == 1);
            CHECK_FALSE(reader.try_has_next_row(error));
            CHECK(error.code == CSVErrorCode::ConversionFailed);
        });
}
#endif

TEST_CASE("Typed chunks share the cursor and construct fresh records", "[typed_reads][typed_chunks]") {
    for_bound_sources("price,ticker,quantity\n"
        "8.75,\"first \"\"symbol\"\"\",12\n16.25,typed,30\n32.5,ordinary,40\n"
        "64.25,penultimate symbol with owned storage,50\n128.5,,60", CSVFormat(),
        [](CSVReader& reader, CSVError& error) {
            ChunkTrade stale{};
            stale.symbol = "stale";
            stale.quantity = -1;
            stale.unmapped = "stale";
            std::vector<ChunkTrade> rows(1, stale);
            CHECK_FALSE(reader.try_read_chunk(rows, 0, error));
            CHECK(error.code == CSVErrorCode::InvalidArgument);
            CHECK(rows.empty());
            CHECK(reader.n_rows() == 0);

#if CSV_EXCEPTIONS_ENABLED
            rows.push_back(stale);
            CHECK_FALSE(reader.read_chunk(rows, 0));
            CHECK(rows.empty());
            CHECK(reader.n_rows() == 0);
#endif

            REQUIRE(reader.try_read_chunk(rows, 1, error));
            REQUIRE_FALSE(error);
            REQUIRE(rows.size() == 1);
            CHECK(rows[0].symbol == "first \"symbol\"");
            CHECK(rows[0].quantity == 12);
            CHECK(rows[0].unmapped == "default metadata for each trade");
            CHECK(reader.n_rows() == 1);

            ChunkTrade next{};
            REQUIRE(reader.try_read_row(next, error));
            CHECK(next.symbol == "typed");
            CHECK(next.quantity == 30);
            CSVRow ordinary;
            REQUIRE(reader.try_read_row(ordinary, error));
            CHECK(ordinary.try_field("ticker", error).get_sv() == "ordinary");
            CHECK(reader.n_rows() == 3);

            // An effectively unbounded limit still only allocates for actual rows.
            const auto limit = (std::numeric_limits<size_t>::max)();
            rows[0].unmapped = "stale";
#if CSV_EXCEPTIONS_ENABLED
            REQUIRE(reader.read_chunk(rows, limit));
#else
            REQUIRE(reader.try_read_chunk(rows, limit, error));
            REQUIRE_FALSE(error);
#endif
            REQUIRE(rows.size() == 2);
            CHECK(rows[0].symbol == "penultimate symbol with owned storage");
            CHECK(rows[0].quantity == 50);
            CHECK(rows[0].unmapped == "default metadata for each trade");
            CHECK(rows[1].symbol.empty());
            CHECK(rows[1].quantity == 60);
            CHECK(rows[1].unmapped == "default metadata for each trade");
            CHECK(reader.n_rows() == 5);

            error = CSVError(CSVErrorCode::InvalidArgument, "previous failure");
            CHECK_FALSE(reader.try_read_chunk(rows, 1, error));
            CHECK_FALSE(error);
            CHECK(rows.empty());
            CHECK(reader.n_rows() == 5);
        });
}

TEST_CASE("Typed chunks apply width policy before committing a record", "[typed_reads][typed_chunks]") {
    const auto policy = GENERATE(VariableColumnPolicy::IGNORE_ROW, VariableColumnPolicy::THROW);
    CSVFormat format;
    format.variable_columns(policy);
    for_bound_sources("id,quantity\n11,21\n12,22,extra\n13,23\n", format,
        [&](CSVReader& reader, CSVError& error) {
            std::vector<ChunkIdentity> rows;
            const bool ok = reader.try_read_chunk(rows, 3, error);
            if (policy == VariableColumnPolicy::THROW) {
                REQUIRE_FALSE(ok);
                REQUIRE(error.code == CSVErrorCode::RowLengthMismatch);
                REQUIRE(rows.size() == 1);
            } else {
                REQUIRE(ok);
                REQUIRE_FALSE(error);
                REQUIRE(rows.size() == 2);
                CHECK(rows[1].id == 13);
                CHECK(rows[1].quantity == 23);
            }
            CHECK(rows[0].id == 11);
            CHECK(rows[0].quantity == 21);
            CHECK(reader.n_rows() == rows.size());
        });
}

TEST_CASE("Typed chunks reject mapped borrowed fields before consuming rows", "[typed_reads][typed_chunks]") {
    for_bound_sources("note,quantity\nfirst,12\nsecond,30\n", CSVFormat(),
        [](CSVReader& reader, CSVError& error) {
#if CSV_EXCEPTIONS_ENABLED
            REQUIRE_THROWS_AS(std::vector<TypedNote>(reader), std::invalid_argument);
            CHECK(reader.n_rows() == 0);
#endif
            std::vector<TypedNote> rows(1);
            CHECK_FALSE(reader.try_read_chunk(rows, 2, error));
            CHECK(error.code == CSVErrorCode::InvalidArgument);
            CHECK(rows.empty());
            CHECK(reader.n_rows() == 0);

            // A typed single-row read may still borrow from the reader.
            TypedNote first{};
            REQUIRE(reader.try_read_row(first, error));
            REQUIRE_FALSE(error);
            CHECK(first.note == "first");
            CHECK(first.quantity == 12);
            CHECK(reader.n_rows() == 1);
        });
}

TEST_CASE("Typed chunks preserve the accepted prefix and the first error",
    "[typed_reads][typed_chunks][explicit_errors]") {
    CSVFormat format;
    format.variable_columns(VariableColumnPolicy::THROW);
    for_bound_sources("price,ticker,quantity\n8.75,committed,12\n16.25,invalid,wrong\nshort\n",
        format, [](CSVReader& reader, CSVError& error) {
            std::vector<TypedTrade> rows;
#if CSV_EXCEPTIONS_ENABLED
            REQUIRE_THROWS_AS(reader.read_chunk(rows, 4), std::runtime_error);
#else
            CHECK_FALSE(reader.try_read_chunk(rows, 4, error));
            CHECK(error.code == CSVErrorCode::ConversionFailed);
            CHECK(error.message().find("Record 2, column 2") != std::string::npos);
#endif
            REQUIRE(rows.size() == 1);
            check_trade(rows[0], "committed", 12, 8.75);
            CHECK(reader.n_rows() == 1);

            CHECK_FALSE(reader.try_read_chunk(rows, 4, error));
            CHECK(error.code == CSVErrorCode::ConversionFailed);
            CHECK(error.message().find("Record 2, column 2") != std::string::npos);
            CHECK(rows.empty());
            CHECK(reader.n_rows() == 1);
        });
}

TEST_CASE("An empty record mapping leaves the first record available", "[typed_reads][explicit_errors]") {
    for_bound_sources("id,quantity\n17,23\n", CSVFormat(), [](CSVReader& reader, CSVError& error) {
        UnmappedTrade unmapped{42};
        REQUIRE_FALSE(reader.try_read_row(unmapped, error));
        REQUIRE(error.code == CSVErrorCode::InvalidArgument);
        CHECK(unmapped.id == 42);
        ChunkIdentity valid{};
        REQUIRE(reader.try_read_row(valid, error));
        CHECK(valid.id == 17);
        CHECK(valid.quantity == 23);
    });
}

TEST_CASE("Vector capacity uses complete data records from the winning delimiter", "[typed_vector]") {
    using namespace csv::internals::parser;
    // The first 64 KiB average 1024 bytes. The complete preview rows average
    // 1040. Counting the partial tail, blank preamble or quoted LF changes it.
    static csv_test::GeneratedFile large("vector_sample.csv"), small("vector_sample_small.csv");
    const bool fits_preview = GENERATE(false, true);
    auto& fixture = fits_preview ? small : large;
    const std::string header = "\xef\xbb\xbf\n" + std::string(100, 'x') + "\nid|note\n";
    const auto& filename = fixture.path([&](std::ostream& out) {
        out << header;
        for (size_t i = 0; i < 65; ++i) {
            const auto id = std::to_string(i);
            const size_t length = i < 64 ? 1024 : 2064;
            // A newline in every row would tie the pipe score with the
            // number of physical lines seen by a single-column candidate.
            out << id << "|\"a" << (i == 0 ? '\n' : ' ')
                << std::string(length - id.size() - 6, 'b') << "\"\n";
        }
        if (fits_preview) return;
        out << "65|\"" << std::string(internals::CSV_HEAD_PREVIEW_SIZE, 'c') << "\"\n";
        for (size_t i = 66; i < csv_test::explicit_errors::large_row_count; ++i)
            out << i << "|remaining note " << i + 1000000 << '\n';
    });
    const std::string mode = GENERATE("guessed", "explicit", "trimmed");
    CAPTURE(mode, fits_preview);
    CSVFormat format = CSVFormat::guess_csv();
    CSVError error;
    if (mode == "explicit") {
        REQUIRE(format.try_delimiter('|', error));
        format.header_row(2);
    } else if (mode == "trimmed") {
        REQUIRE(format.try_trim({' '}, error));
    }
    auto check = [&](CSVParserDriverBase& driver, size_t expected) {
        REQUIRE_FALSE(driver.error());
        REQUIRE(driver.get_resolved_format().format.get_header() == 2);
        RowCollection rows;
        driver.set_output(rows);
        driver.next_header(internals::CSV_CHUNK_SIZE_DEFAULT, 3);
        REQUIRE_FALSE(driver.error());
        for (size_t i = 0; i < 3; ++i) {
            REQUIRE_FALSE(rows.empty());
            driver.pop_header_row();
        }
        CHECK(driver.record_capacity_hint(sizeof(ChunkIdentity)) == expected);
    };
#if !defined(__EMSCRIPTEN__)
    SECTION("Memory-mapped file") {
        const auto size = std::ifstream(filename, std::ios::binary | std::ios::ate).tellg();
        REQUIRE(size > 0);
        MmapParser driver(filename, format);
        const size_t mean = mode == "guessed" ? 1040 : 1024;
        check(driver, fits_preview ? 0 : (static_cast<size_t>(size) - header.size()) / mean);
    }
#endif
    SECTION("File stream") {
        std::ifstream input(filename, std::ios::binary);
        StreamParser<std::ifstream> driver(input, format);
        check(driver, 0);
    }
}
