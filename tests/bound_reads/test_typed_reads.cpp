#include "fixtures.hpp"
#include "internal/parser/driver.hpp"
#include "internal/source/mmap.hpp"
#include "internal/source/stream.hpp"

#include <deque>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <tuple>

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

    struct FactoryMappedTrade {
        std::string symbol;
        int quantity = 0;
        double price = 0;

        static FactoryMappedTrade from_csv_row(const CSVRow& row) {
            CSVError error;
            FactoryMappedTrade result;
            REQUIRE(row.try_field("ticker", error).try_get(result.symbol));
            REQUIRE_FALSE(error);
            REQUIRE(row.try_field("quantity", error).try_get(result.quantity));
            REQUIRE_FALSE(error);
            REQUIRE(row.try_field("price", error).try_get(result.price));
            REQUIRE_FALSE(error);
            return result;
        }
    };

    struct UnmappedTrade { int id; };
    struct SplitMapping { int id, quantity; };
    struct NullMapping { int id; };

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

    // A record that owns its construction with a static factory. The const member
    // makes it non-assignable, so only the construction-based paths apply.
    // The factory uses the checked field API so it compiles in both exception modes.
    struct FactoryTrade {
        const std::string symbol;
        int quantity;

        static FactoryTrade from_csv_row(const CSVRow& row) {
            CSVError error;
            std::string symbol;
            int quantity = 0;
            row.try_field("ticker", error).try_get(symbol);
            row.try_field("quantity", error).try_get(quantity);
#if CSV_EXCEPTIONS_ENABLED
            if (quantity < 0) throw std::domain_error("Negative trade quantity");
#endif
            return FactoryTrade{ symbol, quantity };
        }
    };

    // A factory record that is assignable, so the in-place read_row applies too.
    struct AssignableFactoryTrade {
        std::string symbol;
        int quantity = -1;

        static AssignableFactoryTrade from_csv_row(const CSVRow& row) {
            CSVError error;
            AssignableFactoryTrade trade{};
            row.try_field("ticker", error).try_get(trade.symbol);
            row.try_field("quantity", error).try_get(trade.quantity);
            return trade;
        }
    };

#ifdef CSV_HAS_REFLECTION
    struct ReflectedTypedTrade {
        std::string symbol;
        int quantity;
        double price;
    };

    // [[=csv::Rename]] maps a differently named header; [[=csv::Transient]] omits a member.
    //! [Annotated trade]
    struct AnnotatedTrade {
        [[=csv::Rename("ticker")]] std::string symbol;
        int quantity;
        double price;
        [[=csv::Transient]] std::string scratch = "untouched";
    };
    //! [Annotated trade]

    struct ExplicitTrade {
        [[=csv::Transient]] int units;
        [[=csv::Rename("unused")]] std::string name;
    };

    // [[=csv::Reflectable]] exposes non-public members to reflected reads.
    // Renames also work on private members, mapping underscored fields to headers.
    //! [Private trade]
    class [[=csv::Reflectable]] PrivateTrade {
        [[=csv::Rename("ticker")]] std::string symbol_;
        [[=csv::Rename("quantity")]] int quantity_ = -1;
        [[=csv::Rename("price")]] double price_ = -1;
    public:
        const std::string& symbol() const { return symbol_; }
        int quantity() const { return quantity_; }
        double price() const { return price_; }
    };
    //! [Private trade]

    // Stands in for a third-party type: private fields, no [[=csv::Reflectable]].
    // The caller cannot annotate it, so it is read only with ForcePrivate=true.
    class UnownedTrade {
        [[=csv::Rename("ticker")]] std::string symbol_;
        [[=csv::Rename("quantity")]] int quantity_ = -1;
        [[=csv::Rename("price")]] double price_ = -1;
    public:
        const std::string& symbol() const { return symbol_; }
        int quantity() const { return quantity_; }
        double price() const { return price_; }
    };
#endif
}

#ifdef CSV_HAS_REFLECTION
template<>
struct csv::record_traits<ExplicitTrade> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("ticker", &ExplicitTrade::name), csv::column(2, &ExplicitTrade::units));
    }
};
#endif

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
struct csv::record_traits<FactoryMappedTrade> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("symbol", &FactoryMappedTrade::symbol),
            csv::column("price", &FactoryMappedTrade::price),
            csv::column("quantity", &FactoryMappedTrade::quantity));
    }
};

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
struct csv::record_traits<SplitMapping> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("id", &SplitMapping::id));
        bind(csv::column("quantity", &SplitMapping::quantity));
    }
};

template<>
struct csv::record_traits<NullMapping> {
    template<class Bind>
    static void columns(Bind bind) {
        int NullMapping::*member = nullptr;
        bind(csv::column("id", member));
    }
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

TEST_CASE("Row, binding, mapped and factory reads agree on the same records",
    "[typed_reads][equivalence]") {
    using Snapshot = std::tuple<std::string, int, double>;
    const std::string input = "\xef\xbb\xbf" "price,ticker,quantity,symbol\r\n"
        "8.75,\"first, symbol\",12,wrong first\r\n"
        "16.25,\"line one\r\nline \"\"two\"\"\",30,wrong second\r\n"
        "0.5,third,-4,wrong third\r\n"
        "42.125,\"last \"\"symbol\"\"\",0,wrong last\r\n"
        "-2.75,final,17,wrong final";
    const std::vector<Snapshot> expected{
        {"first, symbol", 12, 8.75},
        {"line one\r\nline \"two\"", 30, 16.25},
        {"third", -4, 0.5},
        {"last \"symbol\"", 0, 42.125},
        {"final", 17, -2.75}
    };

    CSVFormat format;
    format.header_row(0).variable_columns(VariableColumnPolicy::THROW);
#if CSV_ENABLE_THREADS
    const auto workers = GENERATE(0, 1, 4);
    format.threading(workers != 0)
        .speculative_parallel_threads(workers ? workers : 1)
        .speculative_parallel_min_bytes(0);
#endif

    csv_test::for_reader_sources(input, format, [&](CSVReader& reader, CSVError& error) {
        std::vector<Snapshot> actual;
        auto capture = [&](const auto& trade) {
            actual.emplace_back(trade.symbol, trade.quantity, trade.price);
        };

        SECTION("Ordinary rows") {
            CSVRow row;
            while (reader.try_read_row(row, error)) {
                TypedTrade values{};
                REQUIRE(row.try_field("ticker", error).try_get(values.symbol));
                REQUIRE_FALSE(error);
                REQUIRE(row.try_field(2, error).try_get(values.quantity));
                REQUIRE_FALSE(error);
                REQUIRE(row.try_field("price", error).try_get(values.price));
                REQUIRE_FALSE(error);
                capture(values);
            }
        }
        SECTION("Explicit binding") {
            TypedTrade values{};
            auto binding = reader.try_bind_columns(error, column("ticker", values.symbol),
                column("price", values.price), column(2, values.quantity));
            REQUIRE_FALSE(error);
            while (reader.try_read_row(binding, error)) capture(values);
        }
        SECTION("Mapped records") {
            TypedTrade values{};
            while (reader.try_read_row(values, error)) capture(values);
        }
        // The other "symbol" column catches accidentally preferring the traits
        // mapping (or reflection) over FactoryMappedTrade::from_csv_row.
        SECTION("Factory records with competing traits") {
            FactoryMappedTrade values;
            while (reader.try_read_row(values, error)) capture(values);
        }
        SECTION("Mapped chunks including a partial final chunk") {
            std::vector<TypedTrade> chunk;
            while (reader.try_read_chunk(chunk, 2, error))
                for (const auto& trade : chunk) capture(trade);
            CHECK(chunk.empty());
        }
        SECTION("Factory chunks including a partial final chunk") {
            std::vector<FactoryMappedTrade> chunk;
            while (reader.try_read_chunk(chunk, 2, error))
                for (const auto& trade : chunk) capture(trade);
            CHECK(chunk.empty());
        }
#if CSV_EXCEPTIONS_ENABLED
        SECTION("Mapped deserialize") {
            for (const auto& trade : reader.deserialize<TypedTrade>()) capture(trade);
        }
        SECTION("Factory deserialize") {
            for (const auto& trade : reader.deserialize<FactoryMappedTrade>()) capture(trade);
        }
#endif
#ifdef CSV_HAS_REFLECTION
        SECTION("Renamed reflected records") {
            AnnotatedTrade values{};
            while (reader.try_read_row(values, error)) capture(values);
        }
#endif
        REQUIRE_FALSE(error);
        CHECK(actual == expected);
        CHECK(reader.n_rows() == expected.size());
        CHECK(reader.get_col_names() == std::vector<std::string>{"price", "ticker", "quantity", "symbol"});
        CSVRow past_end;
        CHECK_FALSE(reader.try_read_row(past_end, error));
        CHECK_FALSE(error);
        CHECK(reader.n_rows() == expected.size());
    });
}

TEST_CASE("A factory record is detected and routed to the CSVRow path", "[typed_reads][factory]") {
    static_assert(internals::uses_record_factory<FactoryTrade>(),
        "A record with from_csv_row is factory-constructed.");
    static_assert(!internals::supports_record_read<FactoryTrade>(),
        "A factory record reads through the CSVRow path, not the binding engine.");
}

#ifdef CSV_HAS_CXX17
TEST_CASE("try_read_record constructs immutable records from rows", "[typed_reads][factory]") {
    for_bound_sources(typed_trade_input, CSVFormat(), [](CSVReader& reader, CSVError& error) {
        auto first = reader.try_read_record<FactoryTrade>(error);
        REQUIRE(first.has_value());
        REQUIRE_FALSE(error);
        CHECK(first->symbol == "explicit \"first\" symbol");
        CHECK(first->quantity == 12);

        auto second = reader.try_read_record<FactoryTrade>(error);
        REQUIRE(second.has_value());
        CHECK(second->symbol == "explicit second symbol");
        CHECK(second->quantity == 30);

        auto past_end = reader.try_read_record<FactoryTrade>(error);
        CHECK_FALSE(past_end.has_value());
        CHECK_FALSE(error);
    });
}
#endif

TEST_CASE("read_chunk builds a batch of factory records", "[typed_reads][factory]") {
    std::vector<FactoryTrade> trades;
    for_bound_sources(typed_trade_input, CSVFormat(), [&](CSVReader& reader, CSVError& error) {
        REQUIRE(reader.try_read_chunk(trades, 10, error));
        REQUIRE_FALSE(error);
    });
    REQUIRE(trades.size() == 2);
    CHECK(trades[0].symbol == "explicit \"first\" symbol");
    CHECK(trades[0].quantity == 12);
    CHECK(trades[1].symbol == "explicit second symbol");
    CHECK(trades[1].quantity == 30);
}

TEST_CASE("An assignable factory record supports in-place read_row", "[typed_reads][factory]") {
    for_bound_sources(typed_trade_input, CSVFormat(), [](CSVReader& reader, CSVError& error) {
        AssignableFactoryTrade trade{};
        REQUIRE(reader.try_read_row(trade, error));
        REQUIRE_FALSE(error);
        CHECK(trade.symbol == "explicit \"first\" symbol");
        CHECK(trade.quantity == 12);
        REQUIRE(reader.try_read_row(trade, error));
        CHECK_FALSE(reader.try_read_row(trade, error));
        CHECK_FALSE(error);
        CHECK(trade.symbol == "explicit second symbol");
        CHECK(trade.quantity == 30);
    });
}

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("csv::deserialize builds a vector in one call", "[typed_reads][deserialize]") {
    //! [Deserialize example]
    const char input[] = "ticker,quantity\nGLD,12\nSLV,30\n";
    auto trades = csv::deserialize<FactoryTrade>(input);
    //! [Deserialize example]
    REQUIRE(trades.size() == 2);
    CHECK(trades[0].symbol == "GLD");
    CHECK(trades[0].quantity == 12);
    CHECK(trades[1].symbol == "SLV");
    CHECK(trades[1].quantity == 30);
}

TEST_CASE("csv::deserialize also serves record_traits records", "[typed_reads][deserialize]") {
    auto trades = csv::deserialize<TypedTrade>(typed_trade_input);
    REQUIRE(trades.size() == 2);
    check_trade(trades[0], "explicit \"first\" symbol", 12, 8.75);
    check_trade(trades[1], "explicit second symbol", 30, 16.25);
}

TEST_CASE("reader.deserialize drains remaining records", "[typed_reads][deserialize]") {
    for_bound_sources(typed_trade_input, CSVFormat(), [](CSVReader& reader, CSVError&) {
        auto trades = reader.deserialize<TypedTrade>();
        REQUIRE(trades.size() == 2);
        check_trade(trades[0], "explicit \"first\" symbol", 12, 8.75);
        check_trade(trades[1], "explicit second symbol", 30, 16.25);
    });
}
#endif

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

TEST_CASE("Explicit columns override annotations and preserve mapping order", "[typed_reads][reflection]") {
    for_bound_sources(typed_trade_input, CSVFormat(), [](CSVReader& reader, CSVError& error) {
        ExplicitTrade trade{};
        REQUIRE(reader.try_read_row(trade, error));
        REQUIRE_FALSE(error);
        CHECK(trade.name == "explicit \"first\" symbol");
        CHECK(trade.units == 12);
#if CSV_EXCEPTIONS_ENABLED
        const std::vector<ExplicitTrade> rows{trade};
        CHECK_THROWS_AS(csv::serialize<ExplicitTrade>(rows), std::invalid_argument);
        CHECK(csv::serialize<ExplicitTrade>(rows, false) == "\"explicit \"\"first\"\" symbol\",12\n");
#endif
    });
}

TEST_CASE("Rename and Transient annotations map reflected members", "[typed_reads][reflection]") {
    for_bound_sources(typed_trade_input, CSVFormat(), [](CSVReader& reader, CSVError& error) {
        AnnotatedTrade first{};
        REQUIRE(reader.try_read_row(first, error));
        REQUIRE_FALSE(error);
        // "ticker" resolves the renamed symbol member; quantity and price map by name.
        CHECK(first.symbol == "explicit \"first\" symbol");
        CHECK(first.quantity == 12);
        CHECK(first.price == 8.75);
        // The transient member is never bound and keeps its initializer.
        CHECK(first.scratch == "untouched");

        AnnotatedTrade second{};
        REQUIRE(reader.try_read_row(second, error));
        REQUIRE_FALSE(error);
        CHECK(second.symbol == "explicit second symbol");
        CHECK(second.quantity == 30);
        CHECK(second.price == 16.25);
        CHECK(second.scratch == "untouched");
    });
}

TEST_CASE("Reflectable annotation exposes private members to reflected reads",
    "[typed_reads][reflection]") {
    for_bound_sources(typed_trade_input, CSVFormat(), [](CSVReader& reader, CSVError& error) {
        PrivateTrade trade{};
        REQUIRE(reader.try_read_row(trade, error));
        REQUIRE_FALSE(error);
        CHECK(trade.symbol() == "explicit \"first\" symbol");
        CHECK(trade.quantity() == 12);
        CHECK(trade.price() == 8.75);
    });
}

TEST_CASE("ForcePrivate reads private members of an unannotated record",
    "[typed_reads][reflection]") {
    // Without the annotation the type is not a reflected record by default, but
    // the forced read path grants access for this unowned type.
    static_assert(!internals::supports_record_read<UnownedTrade>(),
        "An unannotated private record is not mapped by default.");
    static_assert(internals::supports_record_read<UnownedTrade, /*ForcePrivate=*/true>(),
        "ForcePrivate=true makes the private record mappable.");

    for_bound_sources(typed_trade_input, CSVFormat(), [](CSVReader& reader, CSVError& error) {
        UnownedTrade trade{};
        REQUIRE(reader.try_read_row_forced(trade, error));
        REQUIRE_FALSE(error);
        CHECK(trade.symbol() == "explicit \"first\" symbol");
        CHECK(trade.quantity() == 12);
        CHECK(trade.price() == 8.75);
    });
}

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("ForcePrivate works through the explicit binding and batch paths",
    "[typed_reads][reflection]") {
    SECTION("Explicit bind_record with ForcePrivate") {
        for_bound_sources(typed_trade_input, CSVFormat(), [](CSVReader& reader, CSVError& error) {
            UnownedTrade trade{};
            auto binding = reader.try_bind_record</*ForcePrivate=*/true>(error, trade);
            REQUIRE_FALSE(error);
            REQUIRE(reader.try_read_row(binding, error));
            CHECK(trade.symbol() == "explicit \"first\" symbol");
            CHECK(trade.quantity() == 12);
        });
    }
    SECTION("Zero-sized chunks clear output without consuming a row") {
        for_bound_sources(typed_trade_input, CSVFormat(), [](CSVReader& reader, CSVError& error) {
            std::vector<ReflectedTypedTrade> trades(1);
            CHECK_FALSE(reader.read_chunk(trades, 0));
            CHECK(trades.empty());
            trades.resize(1);
            CHECK_THROWS_AS(reader.read_chunk_forced(trades, 0), std::invalid_argument);
            CHECK(trades.empty());
            CHECK_FALSE(reader.try_read_chunk_forced(trades, 0, error));
            CHECK(error.code == CSVErrorCode::InvalidArgument);
            CHECK(reader.n_rows() == 0);
            CHECK(reader.deserialize_forced<ReflectedTypedTrade>().size() == 2);
        });
    }
    SECTION("Forced batch deserialize") {
        std::vector<UnownedTrade> trades;
        for_bound_sources(typed_trade_input, CSVFormat(), [&](CSVReader& reader, CSVError& error) {
            REQUIRE(reader.try_read_chunk_forced(trades, 10, error));
            REQUIRE_FALSE(error);
        });
        REQUIRE(trades.size() == 2);
        CHECK(trades[0].symbol() == "explicit \"first\" symbol");
        CHECK(trades[0].quantity() == 12);
        CHECK(trades[1].symbol() == "explicit second symbol");
        CHECK(trades[1].quantity() == 30);
    }
}
#endif

TEST_CASE("A call-site rename overrides the Rename annotation", "[typed_reads][reflection]") {
    for_bound_sources("Unit Price,quantity,price\nGLD,12,8.75\n", CSVFormat(),
        [](CSVReader& reader, CSVError& error) {
            AnnotatedTrade trade{};
            // The annotation would bind "ticker"; the call-site rename wins and binds "Unit Price".
            auto binding = reader.try_bind_record(error, trade,
                csv::rename<^^AnnotatedTrade::symbol>("Unit Price"));
            REQUIRE_FALSE(error);
            REQUIRE(reader.try_read_row(binding, error));
            REQUIRE_FALSE(error);
            CHECK(trade.symbol == "GLD");
            CHECK(trade.quantity == 12);
            CHECK(trade.price == 8.75);
        });
}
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

TEST_CASE("Ordered typed chunks resume at the first row needing unescaping", "[typed_reads][typed_chunks]") {
    // A bounded batch must leave the cursor on the next record. Switching
    // back to general decoding must neither skip nor replay a staged row.
    for_bound_sources("\xef\xbb\xbfticker,price,quantity\r\n"
        "first,1.25,12\r\n\"two,\nlines\",2.5,23\r\n"
        "third,3.75,34\r\n\"fourth \"\"symbol\"\"\",4.5,45\r\nlast,5.25,56",
        CSVFormat(), [](CSVReader& reader, CSVError& error) {
            std::vector<TypedTrade> rows;
            REQUIRE(reader.try_read_chunk(rows, 2, error));
            REQUIRE(rows.size() == 2);
            check_trade(rows[0], "first", 12, 1.25);
            check_trade(rows[1], "two,\nlines", 23, 2.5);
            REQUIRE(reader.try_read_chunk(rows, 3, error));
            REQUIRE(rows.size() == 3);
            check_trade(rows[0], "third", 34, 3.75);
            check_trade(rows[1], "fourth \"symbol\"", 45, 4.5);
            check_trade(rows[2], "last", 56, 5.25);
            CHECK(reader.n_rows() == 5);
            CHECK_FALSE(reader.try_read_chunk(rows, 2, error));
            CHECK_FALSE(error);
        });
}

TEST_CASE("An ordered batch leaves the next row available to ordinary reads", "[typed_reads][typed_chunks]") {
    CSVFormat format;
    CSVError setup;
    const bool trim = GENERATE(false, true);
    if (trim) REQUIRE(format.try_trim({' '}, setup));
    for_bound_sources("ticker,price,quantity\nfirst ,1.25,12\nsecond ,2.5,23\nthird,3.75,34",
        format, [&](CSVReader& reader, CSVError& error) {
            std::vector<TypedTrade> rows;
            REQUIRE(reader.try_read_chunk(rows, 2, error));
            REQUIRE(rows.size() == 2);
            check_trade(rows[0], trim ? "first" : "first ", 12, 1.25);
            check_trade(rows[1], trim ? "second" : "second ", 23, 2.5);
            CSVRow next;
            REQUIRE(reader.try_read_row(next, error));
            CHECK(next.try_field(0, error).get_sv() == "third");
            CHECK(reader.n_rows() == 3);
        });
}

TEST_CASE("Typed batches stop at an unterminated last record", "[typed_reads][typed_chunks]") {
    // A prefix mapping must ignore the trailing field even at EOF.
    CSVFormat format;
    std::string data = "quantity,id\n21,11\n23,13";
    const std::string layout = GENERATE("exact", "prefix", "headerless");
    if (layout == "prefix") data = "quantity,id,note\n21,11,a\n23,13,b";
    if (layout == "headerless") {
        format.column_names({"quantity", "id"});
        data = "21,11\n23,13";
    }
    for_bound_sources(data, format, [](CSVReader& reader, CSVError& error) {
        std::vector<ChunkIdentity> rows;
        REQUIRE(reader.try_read_chunk(rows, 5, error));
        REQUIRE(rows.size() == 2);
        CHECK(rows[0].quantity == 21);
        CHECK(rows[0].id == 11);
        CHECK(rows[1].quantity == 23);
        CHECK(rows[1].id == 13);
        CHECK_FALSE(reader.try_read_chunk(rows, 5, error));
        CHECK_FALSE(error);
        CHECK(rows.empty());
        CHECK(reader.n_rows() == 2);
    });
}

TEST_CASE("Typed chunks apply width policy before committing a record", "[typed_reads][typed_chunks]") {
    const auto policy = GENERATE(VariableColumnPolicy::IGNORE_ROW, VariableColumnPolicy::THROW);
    CSVFormat format;
    format.variable_columns(policy);
#if CSV_ENABLE_THREADS
    format.threading(GENERATE(false, true)).speculative_parallel_threads(2).speculative_parallel_min_bytes(0);
#endif
    // A short row can fill every destination of a prefix binding while
    // still violating the three-column input schema.
    const auto input = GENERATE("quantity,id,note\n21,11,a\n22,12\n23,13,b\n",
        "id,quantity\n11,21\n12,22,extra\n13,23\n",
        "quantity,id\n21,11\n22,12,extra\n23,13\n", "quantity,id\n21,11\n22\n23,13\n");
    for_bound_sources(input, format,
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
    const auto input = GENERATE("price,ticker,quantity\n8.75,committed,12\n16.25,invalid,wrong\nshort\n",
        "ticker,price,quantity\ncommitted,8.75,12\ninvalid,16.25,wrong\nshort\n");
    for_bound_sources(input, format,
        [](CSVReader& reader, CSVError& error) {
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

TEST_CASE("Factory batches distinguish invalid requests from terminal width errors",
    "[typed_reads][factory][explicit_errors]") {
    CSVFormat format;
    format.variable_columns(VariableColumnPolicy::THROW);
    for_bound_sources("ticker,quantity\nGLD,12\nSLV\nOIL,30\n", format,
        [](CSVReader& reader, CSVError& error) {
            std::vector<FactoryTrade> trades{{"stale", -1}};
            CHECK_FALSE(reader.try_read_chunk(trades, 0, error));
            CHECK(error.code == CSVErrorCode::InvalidArgument);
            CHECK(trades.empty());
            CHECK(reader.n_rows() == 0);

            REQUIRE(reader.try_read_chunk(trades, 1, error));
            REQUIRE_FALSE(error);
            REQUIRE(trades.size() == 1);
            CHECK(trades.front().symbol == "GLD");
            CHECK(trades.front().quantity == 12);
#if CSV_EXCEPTIONS_ENABLED
            CHECK_FALSE(reader.read_chunk(trades, 0));
            CHECK(trades.empty());
#endif
            CHECK_FALSE(reader.try_read_chunk(trades, 2, error));
            REQUIRE(error.code == CSVErrorCode::RowLengthMismatch);
            CHECK(error.message() == "Line too short SLV");
            CHECK(trades.empty());

            error.clear();
            CHECK_FALSE(reader.try_read_chunk(trades, 1, error));
            CHECK(error.code == CSVErrorCode::RowLengthMismatch);
            CHECK(trades.empty());
#if CSV_EXCEPTIONS_ENABLED
            CHECK_THROWS_WITH(reader.read_chunk(trades, 1), error.message());
#endif
            CHECK(reader.n_rows() == 1);
        });
}

TEST_CASE("Factory batches keep records preceding a width error in the same batch",
    "[typed_reads][factory][explicit_errors]") {
    CSVFormat format;
    format.variable_columns(VariableColumnPolicy::THROW);
    for_bound_sources("ticker,quantity\nGLD,12\nSLV\nOIL,30\n", format,
        [](CSVReader& reader, CSVError& error) {
            std::vector<FactoryTrade> trades;
            SECTION("Checked read") {
                CHECK_FALSE(reader.try_read_chunk(trades, 3, error));
                CHECK(error.code == CSVErrorCode::RowLengthMismatch);
                CHECK(error.message() == "Line too short SLV");
            }
#if CSV_EXCEPTIONS_ENABLED
            SECTION("Throwing read") {
                CHECK_THROWS_WITH(reader.read_chunk(trades, 3), "Line too short SLV");
            }
#endif
            REQUIRE(trades.size() == 1);
            CHECK(trades.front().symbol == "GLD");
            CHECK(trades.front().quantity == 12);
            CHECK(reader.n_rows() == 1);
        });
}

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("Factory exceptions precede later CSV errors and leave following rows unread",
    "[typed_reads][factory][explicit_errors]") {
    CSVFormat format;
    format.variable_columns(VariableColumnPolicy::THROW);
    const bool valid_next = GENERATE(false, true);
    std::string input = "ticker,quantity\nAAPL,100\nGLD,-12\n";
    input += valid_next ? "OIL,30\nSLV\n" : "SLV\nOIL,30\n";
    for_bound_sources(input, format, [&](CSVReader& reader, CSVError& error) {
        std::vector<FactoryTrade> trades;
        SECTION("Checked read") {
            REQUIRE_THROWS_MATCHES(reader.try_read_chunk(trades, 4, error),
                std::domain_error, Catch::Matchers::Message("Negative trade quantity"));
            CHECK_FALSE(error);
        }
        SECTION("Throwing read") {
            REQUIRE_THROWS_MATCHES(reader.read_chunk(trades, 4),
                std::domain_error, Catch::Matchers::Message("Negative trade quantity"));
        }
        REQUIRE(trades.size() == 1);
        CHECK(trades.front().symbol == "AAPL");
        CHECK(trades.front().quantity == 100);
        // As in a single read, the factory consumes the row it rejects.
        CHECK(reader.n_rows() == 2);
        if (valid_next) {
            REQUIRE(reader.try_read_chunk(trades, 1, error));
            REQUIRE_FALSE(error);
            REQUIRE(trades.size() == 1);
            CHECK(trades.front().symbol == "OIL");
            CHECK(trades.front().quantity == 30);
        }
        CHECK_FALSE(reader.try_read_chunk(trades, 1, error));
        CHECK(error.code == CSVErrorCode::RowLengthMismatch);
        CHECK(error.message() == "Line too short SLV");
        CHECK(trades.empty());
    });
}
#endif

TEST_CASE("Rejected bindings leave the first record available", "[typed_reads][explicit_errors]") {
    for_bound_sources("id,quantity\n17,23\n", CSVFormat(), [](CSVReader& reader, CSVError& error) {
        reader.try_bind_columns(error);
        REQUIRE(error.code == CSVErrorCode::InvalidArgument);
        SplitMapping split{41, 42};
        REQUIRE_FALSE(reader.try_read_row(split, error));
        REQUIRE(error.code == CSVErrorCode::InvalidArgument);
        CHECK(split.id == 41);
        CHECK(split.quantity == 42);
        NullMapping missing{43};
        REQUIRE_FALSE(reader.try_read_row(missing, error));
        REQUIRE(error.code == CSVErrorCode::InvalidArgument);
        CHECK(missing.id == 43);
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

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("An initial vector capacity hint is best effort", "[typed_vector]") {
    size_t requested = 1;
    auto reserve = [&](size_t capacity) { requested = capacity; };
    internals::reserve_initial_records(0, 4, reserve);
    internals::reserve_initial_records(5, 4, reserve);
    CHECK(requested == 1);
    internals::reserve_initial_records(4, 4, reserve);
    CHECK(requested == 4);

    REQUIRE_NOTHROW(internals::reserve_initial_records(2, 4, [&](size_t capacity) {
        requested = capacity;
        throw std::bad_alloc();
    }));
    CHECK(requested == 2);
    REQUIRE_THROWS_AS(internals::reserve_initial_records(1, 4, [](size_t) {
        throw std::logic_error("unexpected failure");
    }), std::logic_error);
}
#endif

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
    auto check = [&](ReadDriver& driver, size_t bytes, size_t mean) {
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
        const size_t expected = bytes / mean;
        CHECK(driver.record_capacity_hint(sizeof(ChunkIdentity), true) == expected);
        CHECK(driver.record_capacity_hint(2 * mean, true) == expected);
        CHECK(driver.record_capacity_hint(2 * mean + 1, true) == bytes / (2 * mean + 1));
        CHECK(driver.record_capacity_hint(2 * mean, false) == bytes / (2 * mean));
    };
#if !defined(__EMSCRIPTEN__)
    SECTION("Memory-mapped file") {
        const auto size = std::ifstream(filename, std::ios::binary | std::ios::ate).tellg();
        REQUIRE(size > 0);
        ReadDriver driver(std::unique_ptr<internals::Source>(new internals::MmapSource(filename)), format);
        const size_t mean = mode == "guessed" ? 1040 : 1024;
        check(driver, fits_preview ? 0 : static_cast<size_t>(size) - header.size(), mean);
    }
#endif
    SECTION("File stream") {
        std::ifstream input(filename, std::ios::binary);
        ReadDriver driver(std::unique_ptr<internals::Source>(new internals::StreamSource<std::ifstream>(input)), format);
        check(driver, 0, 1024);
    }
}
