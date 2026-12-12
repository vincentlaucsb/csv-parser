#include "shared/explicit_error_helpers.hpp"
#include "shared/non_seekable_stream.hpp"
#include "internal/parser/mmap.hpp"
#include "internal/parser/stream.hpp"

#include <array>
#include <deque>
#include <limits>
#include <memory>

using namespace csv;

namespace {
    //! [Typed trade declaration]
    struct TypedTrade {
        std::string symbol;
        int quantity;
        double price;
    };
    //! [Typed trade declaration]

    struct TypedNote {
        csv::string_view note;
        int quantity;
    };

    struct ChunkTrade {
        std::string symbol;
        int quantity;
        std::string unmapped = "default metadata for each trade";
    };

    struct UnmappedTrade { int id; };

    struct ChunkIdentity {
        int id;
        int quantity;
    };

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

#if CSV_ENABLE_THREADS
    struct TypedIdentity {
        csv::string_view id;
        int quantity;
    };
#endif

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
struct csv::record_traits<TypedNote> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("note", &TypedNote::note), csv::column("quantity", &TypedNote::quantity));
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
struct csv::record_traits<ChunkIdentity> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("quantity", &ChunkIdentity::quantity), csv::column("id", &ChunkIdentity::id));
    }
};

template<>
struct csv::record_traits<NonmovableTrade> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("ticker", &NonmovableTrade::symbol), csv::column(2, &NonmovableTrade::quantity));
    }
};

#if CSV_ENABLE_THREADS
template<>
struct csv::record_traits<TypedIdentity> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("id", &TypedIdentity::id), csv::column("quantity", &TypedIdentity::quantity));
    }
};
#endif

namespace {
    template<class Validate>
    void for_bound_sources(const std::string& content, const CSVFormat& format, Validate validate) {
        CSVError error;
        SECTION("Filename") {
            FileGuard file("tests/data/fake_data/bound_reads.csv");
            {
                std::ofstream out(file.filename, std::ios::binary);
                REQUIRE(out << content);
            }
            auto reader = CSVReader::try_open(file.filename, error, format);
            REQUIRE(reader);
            REQUIRE_FALSE(error);
            validate(*reader, error);
        }
        SECTION("Non-seekable stream") {
            NonSeekableStream input(content);
            auto reader = CSVReader::try_open(input, error, format);
            REQUIRE(reader);
            REQUIRE_FALSE(error);
            validate(*reader, error);
        }
    }

    void check_inferred_bindings(CSVReader& reader, CSVError& error) {
        int id = 0;
        double price = 0;
        std::string note;
        auto named = reader.try_bind_columns(error, column("price", price), column("note", note));
        REQUIRE_FALSE(error);
#if CSV_EXCEPTIONS_ENABLED
        auto first = reader.bind_columns(price, id);
        auto sparse = reader.bind_columns(column(2, note), column(1, id));
#else
        auto first = reader.try_bind_columns(error, price, id);
        REQUIRE_FALSE(error);
        auto sparse = reader.try_bind_columns(error, column(2, note), column(1, id));
        REQUIRE_FALSE(error);
#endif

        REQUIRE(reader.try_read_row(named, error));
        CHECK(price == 1.25);
        CHECK(note == "line\nwith a \"quote\", and comma");

        CSVRow row;
        REQUIRE(reader.try_read_row(row, error));
        CHECK(row.try_field("ID", error).get_sv() == "22");
        CHECK(row.try_field("Note", error).get_sv() == "two");

        REQUIRE(reader.try_read_row(first, error));
        CHECK(price == 3.75);
        CHECK(id == 33);
        REQUIRE(reader.try_read_row(sparse, error));
        CHECK(id == 44);
        CHECK(note == "four");

#if CSV_EXCEPTIONS_ENABLED
        auto throwing = reader.bind_columns(column("Price", price), column(1, id));
        REQUIRE(reader.read_row(throwing));
#else
        REQUIRE(reader.try_read_row(named, error));
#endif
        CHECK(price == 5.25);
        CHECK_FALSE(reader.try_read_row(first, error));
        CHECK_FALSE(error);
        CHECK_FALSE(reader.try_read_row(row, error));
        CHECK_FALSE(error);
    }

    void check_view_transaction(CSVReader& reader, CSVError& error) {
        csv::string_view note;
        int count = -1;
        auto binding = reader.try_bind_columns(error, note, count);
        REQUIRE_FALSE(error);
        REQUIRE(reader.try_read_row(binding, error));
        REQUIRE(note == "a\"b");
        const auto original = note;
        auto moved_binding = std::move(binding);
        CSVReader moved_reader(std::move(reader));

        std::istringstream other_input("note,count\nother,17\n");
        auto other = CSVReader::try_open(other_input, error);
        REQUIRE(other);
        CHECK_FALSE(other->try_read_row(moved_binding, error));
        CHECK(error.code == CSVErrorCode::InvalidArgument);
        CSVRow ordinary;
        REQUIRE(other->try_read_row(ordinary, error));
        CHECK(ordinary.try_field(0, error).get_sv() == "other");

        CHECK_FALSE(moved_reader.try_read_row(moved_binding, error));
        CHECK(error.code == CSVErrorCode::ConversionFailed);
        CHECK(error.message().find("Record 2, column 1") != std::string::npos);
        CHECK(count == 27);
        CHECK(note == "a\"b");
        CHECK(original == note);
        CHECK_FALSE(moved_reader.try_read_row(ordinary, error));
        CHECK(error.code == CSVErrorCode::ConversionFailed);
    }
}

TEST_CASE("Bound reads share the inferred header and ordinary row cursor", "[bound_reads]") {
    auto format = CSVFormat::guess_csv();
    format.column_names_policy(ColumnNamePolicy::CASE_INSENSITIVE);
    for_bound_sources("Price|ID|Note\n"
        "1.25|11|\"line\nwith a \"\"quote\"\", and comma\"\n"
        "2.50|22|two\n3.75|33|three\n4.50|44|four\n5.25|55|five",
        format, check_inferred_bindings);
}

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("Selected trade columns fill local variables in the Quick Start", "[bound_reads]") {
    for_bound_sources("price,symbol,quantity\n189.25,AAPL,10\n422.50,MSFT,5\n", CSVFormat(),
        [](CSVReader& reader, CSVError&) {
            //! [Local trade variables]
            double unit_price = 0;
            int shares = 0;
            auto binding = reader.bind_columns(csv::column("price", unit_price),
                                               csv::column("quantity", shares));

            double total = 0;
            while (reader.read_row(binding)) {
                total += unit_price * shares;
            }
            //! [Local trade variables]
            CHECK(total == 4005);
        });
}
#endif

TEST_CASE("Positional bound reads start at the first headerless record", "[bound_reads]") {
    CSVFormat format;
    format.no_header();
    for_bound_sources("42,first,99\n43,second,98\n", format, [](CSVReader& reader, CSVError& error) {
        int id = -1;
        std::string name;
        auto binding = reader.try_bind_columns(error, id, name);
        REQUIRE_FALSE(error);
        REQUIRE(reader.try_read_row(binding, error));
        CHECK(id == 42);
        CHECK(name == "first");
    });
}

TEST_CASE("Explicit names bind to headerless data", "[bound_reads]") {
    CSVFormat format;
    format.column_names({"stock", "price"});
    for_bound_sources("EMB,6.25\nGEM,4.50", format, [](CSVReader& reader, CSVError& error) {
        double price = -1;
        auto binding = reader.try_bind_columns(error, column("price", price));
        REQUIRE_FALSE(error);
        REQUIRE(reader.try_read_row(binding, error));
        CHECK(price == 6.25);
    });
}

TEST_CASE("Named binding validation works on header-only input", "[bound_reads]") {
    CSVFormat format;
    format.header_row(0);
    for_bound_sources("stock,price\n", format, [](CSVReader& reader, CSVError& error) {
        double price = -1;
        reader.try_bind_columns(error, column("missing", price));
        CHECK(error.code == CSVErrorCode::ColumnNotFound);
        auto valid = reader.try_bind_columns(error, column("price", price));
        REQUIRE_FALSE(error);
        CHECK_FALSE(reader.try_read_row(valid, error));
        CHECK_FALSE(error);
        CHECK(price == -1);
    });
}

TEST_CASE("Binding identity and views survive reader and binding moves", "[bound_reads]") {
    for_bound_sources("note,count\n\"a\"\"b\",27\nreplacement,invalid\n",
        CSVFormat::guess_csv(), check_view_transaction);
}

TEST_CASE("Bound reads apply width policy to all physical columns", "[bound_reads]") {
    CSVFormat format;
#if CSV_ENABLE_THREADS
    format.threading(GENERATE(false, true));
#endif
    const std::string input = "id,note,price\n1,first,5\n2,short\n3,long,7,extra\n4,last,9";
    int id = -1;
    int price = -1;

    SECTION("Ignore widths that differ from the header") {
        format.variable_columns(VariableColumnPolicy::IGNORE_ROW);
        for_bound_sources(input, format, [&](CSVReader& reader, CSVError& error) {
            auto binding = reader.try_bind_columns(error, column(2, price), column(0, id));
            REQUIRE_FALSE(error);
            REQUIRE(reader.try_read_row(binding, error));
            CHECK(id == 1);
            CHECK(price == 5);
            REQUIRE(reader.try_read_row(binding, error));
            CHECK(id == 4);
            CHECK(price == 9);
            CHECK_FALSE(reader.try_read_row(binding, error));
            CHECK_FALSE(error);
        });
    }

    SECTION("Reject a ragged record without changing either destination") {
        format.variable_columns(VariableColumnPolicy::THROW);
        for_bound_sources(input, format, [&](CSVReader& reader, CSVError& error) {
            auto binding = reader.try_bind_columns(error, column(0, id), column(2, price));
            REQUIRE_FALSE(error);
            REQUIRE(reader.try_read_row(binding, error));
            REQUIRE_FALSE(reader.try_read_row(binding, error));
            CHECK(error.code == CSVErrorCode::RowLengthMismatch);
            CHECK(id == 1);
            CHECK(price == 5);
        });
    }

    SECTION("Keep widths but report a missing selected column") {
        format.variable_columns(VariableColumnPolicy::KEEP);
        for_bound_sources(input, format, [&](CSVReader& reader, CSVError& error) {
            auto binding = reader.try_bind_columns(error, column(0, id), column(2, price));
            REQUIRE_FALSE(error);
            REQUIRE(reader.try_read_row(binding, error));
            REQUIRE_FALSE(reader.try_read_row(binding, error));
            CHECK(error.code == CSVErrorCode::IndexOutOfBounds);
            CHECK(error.message().find("Record 2, column 2") != std::string::npos);
            CHECK(id == 1);
            CHECK(price == 5);
        });
    }
}

#ifdef CSV_HAS_REFLECTION
namespace {
    //! [Reflected trade declaration]
    struct BoundTrade {
        int id = -1;
        double price = -1;
        std::string symbol;
    };
    //! [Reflected trade declaration]
}

TEST_CASE("Reflected bound reads resolve reordered members and a renamed header", "[bound_reads][reflection]") {
    for_bound_sources("Unit Price ($),symbol,id\n8.75,GLD,12\n", CSVFormat::guess_csv(),
        [](CSVReader& reader, CSVError& error) {
            //! [Reflected trade header override]
            BoundTrade trade;
            auto binding = reader.try_bind_record(error, trade,
                csv::rename<^^BoundTrade::price>("Unit Price ($)"));
            REQUIRE_FALSE(error);
            REQUIRE(reader.try_read_row(binding, error));
            CHECK(trade.id == 12);
            CHECK(trade.price == 8.75);
            CHECK(trade.symbol == "GLD");
            //! [Reflected trade header override]
        });
}
#endif

#if CSV_ENABLE_THREADS
namespace {
    constexpr int bound_row_count = 500000;
    constexpr int spanning_row = 75000;
    constexpr size_t bound_chunk_size = internals::CSV_CHUNK_SIZE_DEFAULT;

    std::string make_repair_fixture(size_t spanning_end) {
        std::string content = "id,note,quantity,price\n";
        content.reserve(30 * 1024 * 1024);
        for (int i = 0; i < bound_row_count; ++i) {
            content += std::to_string(i) + ',';
            if (i == spanning_row) {
                // Keep a worker split inside the skipped field on both paths.
                REQUIRE(content.size() < bound_chunk_size / 2);
                content += "\"say \"\"hello\"\",\n";
                while (content.size() < spanning_end)
                    content += "7,looks like a record,9,11\n";
                content += '"';
            } else {
                content += "normal padding across the input window";
            }
            content += ',' + std::to_string(i + 1000000) + ',' + std::to_string(i + 2000000) + '\n';
        }
        // An error after repaired data tests the same record and physical
        // column diagnostics, including transactionality in a validated batch.
        content += "500000,invalid quantity,failure,3000000";
        return content;
    }

    const std::string& repair_fixture_content() {
        static const auto content = make_repair_fixture(bound_chunk_size / 2 + 600000);
        return content;
    }

    const std::string& repair_fixture_path() {
        static csv_test::GeneratedFile fixture("bound_reads_repair.csv");
        return fixture.path([](std::ostream& out) { REQUIRE(out << repair_fixture_content()); });
    }

    using BoundValues = std::array<int, 3>; // price, quantity, id

    CSVError collect_bound_values(CSVReader& reader, std::vector<BoundValues>& values) {
        BoundValues output {{-1, -1, -1}};
        CSVError error;
        auto binding = reader.try_bind_columns(error, column("price", output[0]),
            column("quantity", output[1]), column("id", output[2]));
        REQUIRE_FALSE(error);
        while (reader.try_read_row(binding, error))
            values.push_back(output);
        REQUIRE(values.size() == static_cast<size_t>(bound_row_count));
        CHECK(output == values.back());
        return error;
    }

    void check_repaired_bound_rows(CSVReader& reader, const std::vector<BoundValues>& reference,
        const CSVError& reference_error) {
        std::vector<BoundValues> actual;
        const auto error = collect_bound_values(reader, actual);
        REQUIRE(actual == reference);
        CHECK(error.code == reference_error.code);
        CHECK(error.context == reference_error.context);
        const auto diagnostics = reader.speculative_diagnostics();
        CHECK(diagnostics.chunks > 0);
        // Every other record is entirely unquoted. This repair comes from
        // guessing outside quotes at the targeted split in the long note.
        CHECK(diagnostics.validation_repairs == 1);
    }
}

TEST_CASE("Speculative bound reads repair physical column numbering inside a skipped note",
    "[bound_reads][speculative]") {
    const auto& path = repair_fixture_path();
    CSVError error;
    CSVFormat format;
    format.header_row(0).speculative_parallel_threads(2).speculative_parallel_min_bytes(1);
    REQUIRE(format.try_chunk_size(bound_chunk_size, error));
    auto serial_format = format;
    serial_format.threading(false);
    auto serial = CSVReader::try_open(path, error, serial_format);
    REQUIRE(serial);
    std::vector<BoundValues> reference;
    const auto reference_error = collect_bound_values(*serial, reference);
    CHECK(reference_error.code == CSVErrorCode::ConversionFailed);
    CHECK(reference_error.message().find("Record 500001, column 2") != std::string::npos);
    for (int id : {spanning_row, spanning_row + 1}) {
        const BoundValues expected {{id + 2000000, id + 1000000, id}};
        CHECK(reference[static_cast<size_t>(id)] == expected);
    }

    SECTION("Filename") {
        auto reader = CSVReader::try_open(path, error, format);
        REQUIRE(reader);
        check_repaired_bound_rows(*reader, reference, reference_error);
    }
    SECTION("File stream") {
        std::ifstream input(path, std::ios::binary);
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        check_repaired_bound_rows(*reader, reference, reference_error);
    }
    SECTION("Non-seekable stream") {
        NonSeekableStream input(repair_fixture_content());
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        check_repaired_bound_rows(*reader, reference, reference_error);
    }
}

TEST_CASE("Detached ordinary rows survive a reader move, lookahead, and bound reads",
    "[bound_reads][typed_reads][speculative]") {
    CSVFormat format;
    format.header_row(0).speculative_parallel_threads(2).speculative_parallel_min_bytes(1);
    CSVError error;
    REQUIRE(format.try_chunk_size(bound_chunk_size, error));
    const auto& path = repair_fixture_path();

    const auto validate = [&](CSVReader& reader) {
        // Pass the mmap bootstrap head and leave the following batch partly consumed.
        constexpr int ordinary_rows = 12000;
        CSVRow row;
        int id = -1;
        int quantity = -1;
        auto binding = reader.try_bind_columns(error, column(0, id), column(2, quantity));
        REQUIRE_FALSE(error);
        for (int expected = 0; expected < ordinary_rows; ++expected) {
            REQUIRE(reader.try_read_row(row, error));
            REQUIRE(row.try_field(0, error).try_get(id));
            REQUIRE(id == expected);
        }

        CSVReader moved(std::move(reader));
        REQUIRE(moved.try_has_next_row(error));
        REQUIRE(moved.try_has_next_row(error));
        CHECK_FALSE(error);
        CHECK(moved.n_rows() == static_cast<size_t>(ordinary_rows));
        REQUIRE(moved.try_read_row(binding, error));
        CHECK(id == ordinary_rows);
        CHECK(quantity == ordinary_rows + 1000000);

        TypedNote typed{};
        REQUIRE(moved.try_read_row(typed, error));
        CHECK(typed.note == "normal padding across the input window");
        CHECK(typed.quantity == ordinary_rows + 1000001);

        std::vector<CSVRow> rows;
        int expected = ordinary_rows + 2;
        while (expected < bound_row_count) {
            const auto count = static_cast<size_t>((std::min)(4096, bound_row_count - expected));
            REQUIRE(moved.try_read_chunk(rows, count, error));
            REQUIRE(rows.size() == count);
            for (const auto& item : rows) {
                if (!item.try_field(0, error).try_get(id) || id != expected ||
                    !item.try_field(2, error).try_get(quantity) || quantity != expected + 1000000) {
                    CAPTURE(expected, id, quantity);
                    FAIL("Chunk row does not match the expected record");
                }
                ++expected;
            }
        }
        CHECK(moved.n_rows() == static_cast<size_t>(bound_row_count));
        CHECK_FALSE(moved.try_read_row(binding, error));
        CHECK(error.code == CSVErrorCode::ConversionFailed);
        CHECK(error.message().find("Record 500001, column 2") != std::string::npos);
        CHECK(moved.speculative_diagnostics().chunks > 0);
    };

    SECTION("Filename") {
        auto reader = CSVReader::try_open(path, error, format);
        REQUIRE(reader);
        validate(*reader);
    }
    SECTION("File stream") {
        std::ifstream input(path, std::ios::binary);
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        validate(*reader);
    }
}

TEST_CASE("Lookahead resumes at the first unread speculative bound record",
    "[bound_reads][speculative][has_next_row]") {
    CSVFormat format;
    format.header_row(0).speculative_parallel_threads(2).speculative_parallel_min_bytes(1);
    CSVError error;
    REQUIRE(format.try_chunk_size(bound_chunk_size, error));
    const auto& path = repair_fixture_path();

    const auto validate = [&](CSVReader& reader) {
        // Pass the mmap bootstrap head so the bound worker has populated a
        // speculative batch. Leave unread records in that batch at lookahead.
        constexpr int consumed = 12000;
        int id = -1;
        int quantity = -1;
        auto binding = reader.try_bind_columns(error, column(0, id), column(2, quantity));
        REQUIRE_FALSE(error);
        for (int expected = 0; expected < consumed; ++expected) {
            REQUIRE(reader.try_read_row(binding, error));
            REQUIRE(id == expected);
        }

        CSVReader moved(std::move(reader));
        REQUIRE(moved.try_has_next_row(error));
        REQUIRE(moved.try_has_next_row(error));
        CHECK_FALSE(error);
        CHECK(moved.speculative_diagnostics().chunks > 0);
        CHECK(moved.n_rows() == static_cast<size_t>(consumed));
        CHECK(id == consumed - 1);

        CSVRow row;
        REQUIRE(moved.try_read_row(row, error));
        REQUIRE(row.try_field(0, error).try_get(id));
        CHECK(id == consumed);
        REQUIRE(moved.try_read_row(binding, error));
        CHECK(id == consumed + 1);
        CHECK(quantity == consumed + 1000001);
    };

    SECTION("Filename") {
        auto reader = CSVReader::try_open(path, error, format);
        REQUIRE(reader);
        validate(*reader);
    }
    SECTION("File stream") {
        std::ifstream input(path, std::ios::binary);
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        validate(*reader);
    }
}

TEST_CASE("Alternating speculative bindings and ordinary reads replays original record boundaries",
    "[bound_reads][speculative]") {
    constexpr int groups = 170000;
    const std::string note = "padding for a wider second column";
    std::string content = "id,note\r\n";
    std::vector<size_t> empty_row_offsets;
    for (int i = 0; i < groups; ++i) {
        content += std::to_string(i) + ",\"left\"\"note\"\r\n";
        empty_row_offsets.push_back(content.size());
        content += "\r\n" + std::to_string(i + groups) + ',' + note + "\r\n";
    }

    CSVFormat format;
    CSVError format_error;
    REQUIRE(format.try_chunk_size(internals::CSV_CHUNK_SIZE_FLOOR, format_error));
    format.header_row(0).variable_columns(VariableColumnPolicy::KEEP)
        .speculative_parallel_threads(2).speculative_parallel_min_bytes(1);

    for_bound_sources(content, format, [&](CSVReader& reader, CSVError& error) {
        int id = -1;
        std::string text;
        auto left = reader.try_bind_columns(error, id);
        REQUIRE_FALSE(error);
        auto right = reader.try_bind_columns(error, id, text);
        REQUIRE_FALSE(error);
        CSVRow empty;
        for (int i = 0; i < 25000; ++i) {
            REQUIRE(reader.try_read_row(left, error));
            CHECK(id == i);
            REQUIRE(reader.try_read_row(empty, error));
            CHECK(empty.empty());
            CHECK(empty.byte_offset() == empty_row_offsets[static_cast<size_t>(i)]);
            REQUIRE(reader.try_read_row(right, error));
            CHECK(id == i + groups);
            CHECK(text == note);
        }
        CHECK(reader.speculative_diagnostics().chunks > 0);
    });
}
#endif

TEST_CASE("Bound scalar conversions preserve CSVField values", "[bound_reads]") {
    for_bound_sources("hex,integer,fraction,flag,duration,point,wide\n"
        "  0x2A  ,-16777217,2.0,TrUe,1970-01-02T00:00:00.123Z,1970-01-03T00:00:00Z,3.25\n"
        "-7,19,-1.25,FalSe,1970-01-04T00:00:00Z,1970-01-05T00:00:00Z,9223372036854775808\n",
        CSVFormat(), [](CSVReader& reader, CSVError& error) {
            int hex = 0;
            double integer = 0;
            float fraction = 0;
            bool flag = false;
            std::chrono::milliseconds duration(0);
            std::chrono::time_point<std::chrono::system_clock, std::chrono::seconds> point;
            long double wide = -1;
            auto binding = reader.try_bind_columns(error, hex, integer, fraction, flag, duration, point, wide);
            REQUIRE_FALSE(error);

            REQUIRE(reader.try_read_row(binding, error));
            CHECK(hex == 42);
            CHECK(integer == -16777217.0);
            CHECK(fraction == 2.0f);
            CHECK(flag);
            CHECK(duration == std::chrono::milliseconds(86400123));
            CHECK(point.time_since_epoch() == std::chrono::seconds(172800));
            CHECK(wide == 3.25L);

            REQUIRE(reader.try_read_row(binding, error));
            CHECK(hex == -7);
            CHECK(integer == 19.0);
            CHECK(fraction == -1.25f);
            CHECK_FALSE(flag);
            CHECK(duration == std::chrono::milliseconds(259200000));
            CHECK(point.time_since_epoch() == std::chrono::seconds(345600));
            // The explicit long double overload treats bigint differently from double.
            long double wide_reference = -1;
            REQUIRE(CSVField("9223372036854775808").try_get(wide_reference));
            CHECK(wide == wide_reference);
        });
}

TEST_CASE("Bound integer conversion preserves the signed 64-bit endpoints", "[bound_reads]") {
    for_bound_sources("min,max\n"
        "-9223372036854775808,9223372036854775807\n",
        CSVFormat(), [](CSVReader& reader, CSVError& error) {
            std::int64_t lowest = 0;
            std::int64_t highest = 0;
            auto binding = reader.try_bind_columns(error, lowest, highest);
            REQUIRE_FALSE(error);
            REQUIRE(reader.try_read_row(binding, error));
            CHECK(lowest == (std::numeric_limits<std::int64_t>::min)());
            CHECK(highest == (std::numeric_limits<std::int64_t>::max)());
        });
}

namespace {
    template<class T>
    void check_bound_conversion_failure(const char* valid, const char* invalid, T expected,
        CSVConversionError reason) {
        const std::string input = std::string("id,value\n11,") + valid + "\n22," + invalid + '\n';
        for_bound_sources(input, CSVFormat(), [&](CSVReader& reader, CSVError& error) {
            T reference = expected;
            CSVConversionError field_error;
            REQUIRE_FALSE(CSVField(invalid).try_get(reference, field_error));
            REQUIRE(field_error == reason);

            int id = 0;
            T value{};
            auto binding = reader.try_bind_columns(error, id, value);
            REQUIRE_FALSE(error);
            REQUIRE(reader.try_read_row(binding, error));
            CHECK(id == 11);
            CHECK(value == expected);

            REQUIRE_FALSE(reader.try_read_row(binding, error));
            CHECK(error.code == CSVErrorCode::ConversionFailed);
            CHECK(error.message() == std::string("Record 2, column 1: ") + csv_conversion_error_message(reason));
            CHECK(id == 11);
            CHECK(value == expected);
        });
    }
}

TEST_CASE("Bound scalar conversion failures preserve CSVField errors and committed outputs", "[bound_reads]") {
    SECTION("Fraction to integer") {
        check_bound_conversion_failure("7", "1.25", 7, CSVConversionError::FloatToInt);
    }
    SECTION("Integral-looking float to integer") {
        check_bound_conversion_failure("7", "2.0", 7, CSVConversionError::FloatToInt);
    }
    SECTION("Negative to unsigned") {
        check_bound_conversion_failure("9", "-1", 9u, CSVConversionError::NegativeToUnsigned);
    }
    SECTION("Narrow integer overflow") {
        check_bound_conversion_failure("5", "128", static_cast<signed char>(5), CSVConversionError::Overflow);
    }
    SECTION("Below signed 64-bit minimum") {
        check_bound_conversion_failure("-9223372036854775808", "-9223372036854775809",
            (std::numeric_limits<std::int64_t>::min)(), CSVConversionError::Overflow);
    }
    SECTION("Bigint to double") {
        check_bound_conversion_failure("3.25", "9223372036854775808", 3.25, CSVConversionError::Overflow);
    }
    SECTION("Malformed number") {
        check_bound_conversion_failure("6", "21junk", 6, CSVConversionError::NotANumber);
    }
    SECTION("Empty number") {
        check_bound_conversion_failure("6", "", 6, CSVConversionError::NotANumber);
    }
    SECTION("Boolean to integer") {
        check_bound_conversion_failure("8", "TRUE", 8, CSVConversionError::NotANumber);
    }
    SECTION("Integer to boolean") {
        check_bound_conversion_failure("true", "1", true, CSVConversionError::NotANumber);
    }
    SECTION("Integer to timestamp") {
        check_bound_conversion_failure("1970-01-02T00:00:00Z", "123", std::chrono::seconds(86400),
            CSVConversionError::NotANumber);
    }
}

TEST_CASE("Lookahead counts filtered records in bound conversion errors", "[bound_reads][has_next_row]") {
    CSVFormat format;
    format.header_row(0).variable_columns(VariableColumnPolicy::IGNORE_ROW);
    for_bound_sources("id,quantity\n11,21\n22\n33,invalid\n", format,
        [](CSVReader& reader, CSVError& error) {
            int id = -1;
            int quantity = -1;
            auto binding = reader.try_bind_columns(error, id, quantity);
            REQUIRE_FALSE(error);
            REQUIRE(reader.try_read_row(binding, error));
            REQUIRE(reader.try_has_next_row(error));
            REQUIRE(reader.try_has_next_row(error));
            CHECK_FALSE(error);
            CHECK(reader.n_rows() == 1);
            CHECK_FALSE(reader.try_read_row(binding, error));
            CHECK(error.code == CSVErrorCode::ConversionFailed);
            CHECK(error.message().find("Record 3, column 1") != std::string::npos);
            CHECK(id == 11);
            CHECK(quantity == 21);
            CHECK_FALSE(reader.try_has_next_row(error));
            CHECK(error.code == CSVErrorCode::ConversionFailed);
        });
}

namespace {
    constexpr int numbered_rows = 500000;
    constexpr int first_numbered_id = 8;

    void append_split_row(std::string& input, const char* id, const char* quantity, size_t boundary) {
        input += id;
        input += ',';
        const std::string end = std::string(",") + quantity + "\r\n";
        input.append(boundary + 1 - input.size() - end.size(), 'x');
        input += end;
    }

    std::string make_bound_resume_input() {
        std::string input = "\xef\xbb\xbfid,note,quantity\r\n"
            "1,first,11\r\n2,\"two\n\"\"quoted\",22\r\n";
        // Put CR at the end of the mapped head and at the end of the first
        // stream window. Each following LF must be skipped exactly once.
        append_split_row(input, "3", "33", internals::CSV_HEAD_PREVIEW_SIZE);
        append_split_row(input, "4", "44", internals::CSV_CHUNK_SIZE_DEFAULT);
        for (int i = 0; i < numbered_rows; ++i) {
            input += std::to_string(first_numbered_id + i) + ",padding,55\r\n";
        }
        input += "6,peek,66\r\n7,last,77";
        return input;
    }

    void check_bound_resume(CSVReader& reader, CSVError& error) {
        int id = -1;
        std::string note;
        auto named = reader.try_bind_columns(error, column("note", note), column("id", id));
        REQUIRE_FALSE(error);
        REQUIRE(reader.try_read_row(named, error));
        CHECK(id == 1);
        CHECK(note == "first");

        CSVReader moved(std::move(reader));
        REQUIRE(moved.try_read_row(named, error));
        CHECK(id == 2);
        CHECK(note == "two\n\"quoted");

        int quantity = -1;
        auto sparse = moved.try_bind_columns(error, column(0, id), column(2, quantity));
        REQUIRE_FALSE(error);
        for (int expected : {3, 4}) {
            REQUIRE(moved.try_read_row(sparse, error));
            CHECK(id == expected);
            CHECK(quantity == expected * 11);
        }
        for (int expected = first_numbered_id; expected < first_numbered_id + numbered_rows; ++expected) {
            if (!moved.try_read_row(sparse, error) || id != expected || quantity != 55) {
                CAPTURE(expected, id, quantity, error.message());
                FAIL("Bound read did not return the expected record");
            }
        }

        REQUIRE(moved.try_has_next_row(error));
        REQUIRE(moved.try_has_next_row(error));
        CSVRow row;
        REQUIRE(moved.try_read_row(row, error));
        CHECK(row.try_field(1, error).get_sv() == "peek");
        REQUIRE(moved.try_read_row(sparse, error));
        CHECK(id == 7);
        CHECK(quantity == 77);
        CHECK_FALSE(moved.try_read_row(sparse, error));
        CHECK_FALSE(error);
        CHECK(moved.n_rows() == numbered_rows + 6);
    }

    using namespace csv::internals::parser;

#if CSV_EXCEPTIONS_ENABLED
    struct InterruptedRow {};
#endif

    struct BoundRowObservation {
#if CSV_EXCEPTIONS_ENABLED
        bool interrupt = false;
#endif
        std::string field;
        size_t offset = 0;
    };

    BoundRowSink make_observing_sink(const std::vector<size_t>& columns, BoundRowObservation& seen) {
        return BoundRowSink{columns, &seen, [](void*) {},
            [](void* context, size_t, csv::string_view field) {
                static_cast<BoundRowObservation*>(context)->field.assign(field.data(), field.size());
            },
            [](void* context, size_t, csv::string_view, size_t offset) {
                auto& row = *static_cast<BoundRowObservation*>(context);
                row.offset = offset;
#if CSV_EXCEPTIONS_ENABLED
                if (row.interrupt) throw InterruptedRow{};
#endif
            }};
    }

    void check_bound_observation(const BoundRowObservation& seen, const char* expected, size_t offset) {
        CHECK(seen.field == expected);
        CHECK(seen.offset == offset);
    }

    void check_bound_retry(CSVParserDriverBase& driver, BoundRowSink& sink, BoundRowObservation& seen,
        const char* expected, size_t offset) {
#if CSV_EXCEPTIONS_ENABLED
        seen.interrupt = true;
        REQUIRE_THROWS_AS(driver.next_bound(internals::CSV_CHUNK_SIZE_DEFAULT, sink), InterruptedRow);
        check_bound_observation(seen, expected, offset);
        seen.interrupt = false;
#endif
        seen.field.clear();
        seen.offset = 0;
        REQUIRE(driver.next_bound(internals::CSV_CHUNK_SIZE_DEFAULT, sink));
        check_bound_observation(seen, expected, offset);
    }

    void check_bound_driver_resume(CSVParserDriverBase& driver, const std::string& input) {
        BoundRowObservation seen;
        const std::vector<size_t> columns{1};
        auto sink = make_observing_sink(columns, seen);

        // The small input fits in a single exhausted window. Check that a
        // sink failure preserves the BOM skip and the resumed row's boundary.
        check_bound_retry(driver, sink, seen, "first", 3);
        check_bound_retry(driver, sink, seen, "sec\nond\"", input.find("22,"));
        // Consume the unterminated last row directly through the retained scanner.
        REQUIRE(driver.next_bound(internals::CSV_CHUNK_SIZE_DEFAULT, sink));
        check_bound_observation(seen, "last", input.find("33,"));
        CHECK_FALSE(driver.next_bound(internals::CSV_CHUNK_SIZE_DEFAULT, sink));
        CHECK_FALSE(driver.error());
    }
}

TEST_CASE("Serial bound reads resume within and across source windows", "[bound_reads]") {
    CSVFormat format;
    format.header_row(0).threading(false).variable_columns(VariableColumnPolicy::THROW);
    CSVError error;
    REQUIRE(format.try_chunk_size(internals::CSV_CHUNK_SIZE_DEFAULT, error));
    for_bound_sources(make_bound_resume_input(), format, check_bound_resume);
}

TEST_CASE("Serial bound scanner retries interrupted rows and finishes a resumed row at EOF",
    "[bound_reads]") {
    CSVFormat format;
    format.no_header().threading(false);
    const std::string input = "\xef\xbb\xbf" "11,first\r\n22,\"sec\nond\"\"\"\r\n33,last";

#if !defined(__EMSCRIPTEN__)
    SECTION("Memory-mapped file") {
        FileGuard file("tests/data/fake_data/bound_retry.csv");
        {
            std::ofstream out(file.filename, std::ios::binary);
            REQUIRE(out << input);
        }
        MmapParser driver(file.filename, format);
        check_bound_driver_resume(driver, input);
    }
#endif
    SECTION("Non-seekable stream") {
        NonSeekableStream stream(input);
        StreamParser<NonSeekableStream> driver(stream, format);
        check_bound_driver_resume(driver, input);
    }
}

TEST_CASE("Vector capacity uses complete data records from the winning delimiter", "[typed_vector]") {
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

#if CSV_ENABLE_THREADS
TEST_CASE("Typed readers preserve unread records after speculative repair",
    "[typed_reads][bound_reads][speculative]") {
    const bool short_row = GENERATE(false, true);
    const int last_typed = spanning_row + 1;
    const int first_unread = last_typed + 1;
    const std::string unread_id = std::to_string(first_unread);
    const std::string short_record = unread_id + ",width marker";
    // Keep the note open through a worker split to force speculative repair.
    std::string content = make_repair_fixture(4 * bound_chunk_size / 5);
    const size_t unread_line = content.find('\n' + unread_id + ',');
    REQUIRE(unread_line != std::string::npos);
    const size_t unread_offset = unread_line + 1;
    if (short_row) {
        content.replace(unread_offset, content.find('\n', unread_offset) - unread_offset, short_record);
    }

    CSVError error;
    CSVFormat format;
    format.header_row(0).variable_columns(VariableColumnPolicy::THROW)
        .speculative_parallel_threads(4).speculative_parallel_min_bytes(1);
    REQUIRE(format.try_chunk_size(bound_chunk_size, error));
    const auto validate = [&](CSVReader& reader) {
        TypedIdentity record{};
        const auto check_typed_row = [&](CSVReader& input, int i) {
            if (!input.try_read_row(record, error) || record.quantity != i + 1000000) {
                CAPTURE(i, record.quantity, error.message());
                FAIL("Typed read did not return the expected record");
            }
        };
        constexpr int past_preview = 12000;
        for (int i = 0; i < past_preview; ++i) check_typed_row(reader, i);
        CSVReader initial(std::move(reader));
        const auto first_chunks = initial.speculative_diagnostics().chunks;
        REQUIRE(first_chunks > 0);

        // Move again just before reading the repaired record.
        for (int i = past_preview; i < spanning_row; ++i) check_typed_row(initial, i);
        CSVReader moved(std::move(initial));
        CHECK(moved.speculative_diagnostics().chunks == first_chunks);

        for (int i = spanning_row; i <= last_typed; ++i) check_typed_row(moved, i);
        CHECK(record.id == std::to_string(last_typed));
        const auto published = record.id;
        CHECK(moved.speculative_diagnostics().validation_repairs > 0);
        CHECK(moved.n_rows() == static_cast<size_t>(first_unread));
        CHECK(published == std::to_string(last_typed));

        CSVRow ordinary;
        if (short_row) {
            REQUIRE_FALSE(moved.try_read_row(record, error));
            CHECK(error.code == CSVErrorCode::RowLengthMismatch);
            CHECK(error.message() == "Line too short " + short_record);
            CHECK(record.id == published);
            CHECK(record.quantity == last_typed + 1000000);
            CHECK(moved.n_rows() == static_cast<size_t>(first_unread));
            REQUIRE_FALSE(moved.try_read_row(ordinary, error));
            CHECK(error.code == CSVErrorCode::RowLengthMismatch);
            return;
        }

        REQUIRE(moved.try_read_row(ordinary, error));
        CHECK(ordinary.byte_offset() == unread_offset);
        CHECK(ordinary.try_field(0, error).get_sv() == unread_id);
        CHECK(ordinary.try_field(1, error).get_sv() == "normal padding across the input window");
        CHECK(ordinary.try_field(3, error).get_sv() == std::to_string(first_unread + 2000000));
        CHECK(published == std::to_string(last_typed));

        for (int i = first_unread + 1; i < bound_row_count; ++i) {
            if (!moved.try_read_row(record, error) || record.quantity != i + 1000000) {
                CAPTURE(i, record.quantity, error.message());
                FAIL("Typed read did not resume at the expected record");
            }
        }
        REQUIRE_FALSE(moved.try_read_row(record, error));
        CHECK(error.code == CSVErrorCode::ConversionFailed);
        CHECK(error.message().find("Record 500001, column 2") != std::string::npos);
        CHECK(record.id == "499999");
        CHECK(record.quantity == 1499999);
        CHECK(moved.n_rows() == static_cast<size_t>(bound_row_count));
    };

#if !defined(__EMSCRIPTEN__)
    SECTION("Memory-mapped file") {
        FileGuard file("tests/data/fake_data/typed_move_after_repair.csv");
        {
            std::ofstream out(file.filename, std::ios::binary);
            REQUIRE(out << content);
        }
        auto reader = CSVReader::try_open(file.filename, error, format);
        REQUIRE(reader);
        validate(*reader);
    }
#endif
    SECTION("Non-seekable stream") {
        NonSeekableStream input(content);
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        validate(*reader);
    }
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

#if CSV_ENABLE_THREADS
TEST_CASE("Typed chunks preserve cursor order across speculative and serial source windows",
    "[typed_reads][typed_chunks][speculative]") {
    const bool threaded = GENERATE(false, true);
    CSVError error;
    CSVFormat format;
    format.header_row(0).threading(threaded)
        .speculative_parallel_threads(2).speculative_parallel_min_bytes(1);
    REQUIRE(format.try_chunk_size(bound_chunk_size, error));
    const auto validate = [&](CSVReader& reader) {
        std::vector<ChunkIdentity> rows;
        // Switching this scalar mapping to batches must resume at the first
        // unread staged record, even with a worker window already queued.
        ChunkIdentity first{};
        REQUIRE(reader.try_read_row(first, error));
        REQUIRE(first.id == 0);
        REQUIRE(first.quantity == 1000000);
        int next = 1;
        const auto check_rows = [&]() {
            for (const auto& row : rows) {
                if (row.id != next || row.quantity != next + 1000000) {
                    CAPTURE(next, row.id, row.quantity);
                    FAIL("Typed chunk did not return the next record");
                }
                ++next;
            }
            CHECK(reader.n_rows() == static_cast<size_t>(next));
        };
        // Include the repaired quoted record and span multiple source windows.
        while (next < bound_row_count - 3) {
            const auto limit = static_cast<size_t>((std::min)(65536, bound_row_count - 3 - next));
            REQUIRE(reader.try_read_chunk(rows, limit, error));
            REQUIRE_FALSE(error);
            REQUIRE(rows.size() == limit);
            check_rows();
        }
        if (threaded) {
            CHECK(reader.speculative_diagnostics().chunks > 1);
            CHECK(reader.speculative_diagnostics().validation_repairs > 0);
        }

        CHECK_FALSE(reader.try_read_chunk(rows, 4, error));
        CHECK(error.code == CSVErrorCode::ConversionFailed);
        CHECK(error.message().find("Record 500001, column 2") != std::string::npos);
        REQUIRE(rows.size() == 3);
        check_rows();
        CHECK(next == bound_row_count);
    };

    const auto& filename = repair_fixture_path();
#if !defined(__EMSCRIPTEN__)
    SECTION("Memory-mapped file") {
        auto reader = CSVReader::try_open(filename, error, format);
        REQUIRE(reader);
        validate(*reader);
    }
#endif
    SECTION("File stream") {
        std::ifstream input(filename, std::ios::binary);
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        validate(*reader);
    }
}
#endif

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
