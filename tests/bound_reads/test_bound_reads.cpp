#include "fixtures.hpp"
#include "internal/parser/driver.hpp"
#include "internal/source/mmap.hpp"
#include "internal/source/stream.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

using namespace csv;
using csv_test::bound_reads::for_bound_sources;

namespace {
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

TEST_CASE("Bound scanner advances individual scalars across skipped and escaped fields", "[bound_reads]") {
    // A failed prefix must leave that field for the normal callback, with
    // no replay of earlier fields and no change to the physical width.
    using namespace csv::internals::parser;
    struct Trace {
        std::vector<int> prefixes;
        std::vector<std::string> scanned;
        size_t width = 0;
    } trace;
    const auto integer = [](void* record, const char* pos, const char* end,
        internals::BoundStringScan*) -> const char* {
        int number;
        if (!classify_scalar::parse_integer_prefix(pos, end, number)) return nullptr;
        static_cast<Trace*>(record)->prefixes.push_back(number);
        return pos;
    };
    const std::vector<size_t> columns{1, 2, 4, 5, 6, 7};
    const BoundRowSink::Read readers[] = {integer, nullptr, integer, integer, integer, integer};
    BoundRowSink sink{columns, readers, &trace, nullptr, &trace, [](void*) {},
        [](void* context, size_t, csv::string_view field) {
            static_cast<Trace*>(context)->scanned.emplace_back(field.data(), field.size());
        },
        [](void* context, size_t width, csv::string_view, size_t) {
            static_cast<Trace*>(context)->width = width;
        }};
    BoundScanner scanner(internals::make_parse_flags(',', '"'), internals::WhitespaceMap{});
    scanner.parse_chunk("skip,12,\"say \"\"hi\"\"\",\"skip,me\",23,34x,\"56\",78\r\n", {}, sink);
    CHECK(trace.width == 8);
    CHECK(trace.prefixes == std::vector<int>{12, 23, 34, 78});
    CHECK(trace.scanned == std::vector<std::string>{"say \"hi\"", "34x", "56"});
}

TEST_CASE("Sparse scalar bindings resume after quoted text and reject partial numbers", "[bound_reads]") {
    CSVFormat format;
    format.header_row(0);
#if CSV_ENABLE_THREADS
    format.threading(GENERATE(false, true)).speculative_parallel_threads(2).speculative_parallel_min_bytes(0);
#endif
    for_bound_sources("unused,qty,note,price,ignore,active,date\n"
        "a,12,\"say \"\"hi\"\",\nnext\",2.75,b,true,1970-01-02\r\n"
        "c,\"14\",short,\"0.5\",d,false,1970-01-03\n"
        "e,16,broken,6.25x,f,true,1970-01-04", format, [](CSVReader& reader, CSVError& error) {
            int qty = 0;
            double price = 0;
            bool active = false;
            std::chrono::hours day{};
            csv::string_view note;
            auto binding = reader.try_bind_columns(error, column("price", price), column("qty", qty),
                column("note", note), column("date", day), column("active", active));
            REQUIRE_FALSE(error);
            REQUIRE(reader.try_read_row(binding, error));
            CHECK(qty == 12);
            CHECK(note == "say \"hi\",\nnext");
            CHECK(price == 2.75);
            CHECK(active);
            CHECK(day.count() == 24);
            REQUIRE(reader.try_read_row(binding, error));
            CHECK(qty == 14);
            CHECK(price == 0.5);
            CHECK_FALSE(active);
            CHECK(day.count() == 48);
            REQUIRE_FALSE(reader.try_read_row(binding, error));
            CHECK(error.code == CSVErrorCode::ConversionFailed);
            CHECK(qty == 14);
            CHECK(price == 0.5);
            CHECK(note == "short");
        });
}

TEST_CASE("Custom separators preserve field boundaries in complete and sparse bindings", "[bound_reads][dialect]") {
    const char delimiter = GENERATE('^', '.', '|');
    const char quote = delimiter == '|' ? '\'' : '"';
    const bool sparse = GENERATE(false, true);
    CSVFormat format;
    CSVError config_error;
    REQUIRE(format.try_delimiter(delimiter, config_error));
    REQUIRE(format.try_quote(quote, config_error));
    format.header_row(0);
#if CSV_ENABLE_THREADS
    const bool threaded = GENERATE(false, true);
    format.threading(threaded).speculative_parallel_threads(2).speculative_parallel_min_bytes(0);
    REQUIRE(format.try_chunk_size(internals::CSV_CHUNK_SIZE_FLOOR, config_error));
#endif

    // With a dot delimiter the first two fields look like one float.
    std::string input = "price,id,note,qty\n";
    std::string pair = "12,34,first record,56\n13,35,\"second, record\",57\n";
    std::replace(input.begin(), input.end(), ',', delimiter);
    std::replace(pair.begin(), pair.end(), ',', delimiter);
    std::replace(pair.begin(), pair.end(), '"', quote);
    for (size_t i = 0; i < 250000; ++i) input += pair;

    for_bound_sources(input, format, [&](CSVReader& reader, CSVError& error) {
        double price = 0;
        int id = 0, quantity = 0;
        csv::string_view note;
        auto full = reader.try_bind_columns(error, price, id, note, quantity);
        REQUIRE_FALSE(error);
        auto projection = reader.try_bind_columns(error, column("qty", quantity), column("price", price));
        REQUIRE_FALSE(error);
        const std::string second = std::string("second") + delimiter + " record";
        size_t rows = 0;
        while (sparse ? reader.try_read_row(projection, error) : reader.try_read_row(full, error)) {
            const int offset = static_cast<int>(rows % 2);
            if (price != 12 + offset || quantity != 56 + offset ||
                (!sparse && (id != 34 + offset || note != (offset ? second : "first record"))))
                break;
            ++rows;
        }
        REQUIRE_FALSE(error);
        CHECK(rows == 500000);
#if CSV_ENABLE_THREADS
        CHECK((reader.speculative_diagnostics().chunks > 0) == threaded);
#endif
    });
}

TEST_CASE("Ordered bindings validate scalar boundaries before publishing", "[bound_reads][ordered]") {
    const auto bad = GENERATE(as<std::string>{}, "42x,1.5,true,1970-01-02", "42,1e+,true,1970-01-02",
        "42,1.5,falsex,1970-01-02", "42,1.5,true,1970-01-02x", "-1,1.5,true,1970-01-02");
    CSVFormat format;
    format.header_row(0).threading(false);
    for_bound_sources("label,id,rate,flag,day\r\n"
        "first,12,1.25e2,TrUe,1970-01-02\r\n"
        "\"second, item\",13,-0,false,1970-01-03\n"
        "third,14,-0.0,true,1970-01-04\n"
        "invalid," + bad + "\n", format, [](CSVReader& reader, CSVError& error) {
            csv::string_view label;
            unsigned id = 0;
            double rate = 0;
            bool flag = false;
            std::chrono::hours day{};
            auto binding = reader.try_bind_columns(error, label, id, rate, flag, day);
            REQUIRE_FALSE(error);
            REQUIRE(reader.try_read_row(binding, error));
            CHECK(label == "first");
            CHECK(id == 12);
            CHECK(rate == 125);
            CHECK(flag);
            CHECK(day.count() == 24);
            REQUIRE(reader.try_read_row(binding, error));
            CHECK(label == "second, item");
            CHECK_FALSE(std::signbit(rate));
            CHECK_FALSE(flag);
            REQUIRE(reader.try_read_row(binding, error));
            CHECK_FALSE(reader.try_read_row(binding, error));
            CHECK(error.code == CSVErrorCode::ConversionFailed);
            CHECK(label == "third");
            CHECK(id == 14);
            CHECK(std::signbit(rate));
            CHECK(flag);
            CHECK(day.count() == 72);
        });
}

TEST_CASE("Permuted scalar reads report errors in binding order", "[bound_reads][ordered]") {
    // On the last row the first invalid field on disk is the last
    // destination. Retrying that row must preserve both error precedence
    // and the view from the previous successful publication.
    for_bound_sources("score,enabled,name\n1.5,true,one\n2.75,false,two\nwrong,trueX,three\n",
        CSVFormat(), [](CSVReader& reader, CSVError& error) {
            csv::string_view name;
            bool enabled = false;
            double score = 0;
            auto binding = reader.try_bind_columns(error, column("name", name),
                column("enabled", enabled), column("score", score));
            REQUIRE_FALSE(error);
            REQUIRE(reader.try_read_row(binding, error));
            REQUIRE(reader.try_read_row(binding, error));
            CHECK_FALSE(reader.try_read_row(binding, error));
            CHECK(error.code == CSVErrorCode::ConversionFailed);
            CHECK(error.message().find("Record 3, column 1") != std::string::npos);
            CHECK(name == "two");
            CHECK_FALSE(enabled);
            CHECK(score == 2.75);
        });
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
namespace {
    const char quick_start_trades[] = "price,symbol,quantity\n189.25,AAPL,10\n422.50,MSFT,5\n";
}

TEST_CASE("Iterate over trades in the Quick Start", "[read_ints_iter]") {
    for_bound_sources(quick_start_trades, CSVFormat::guess_csv(),
        [](CSVReader& reader, CSVError&) {
            //! [Iterator trade total]
            double total = 0;
            for (const auto& row : reader) {
                total += row["price"].get<double>() * row["quantity"].get<int>();
            }
            //! [Iterator trade total]
            CHECK(total == 4005);
        });
}

TEST_CASE("Selected trade columns fill local variables in the Quick Start", "[bound_reads]") {
    for_bound_sources(quick_start_trades, CSVFormat(),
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

namespace {
    class ViewReader : public CSVReader {
    public:
        explicit ViewReader(CSVReader&& reader) : CSVReader(std::move(reader)) {}

#if CSV_ENABLE_THREADS
        const char* source_at(size_t offset) const {
            return parser->resident_text(offset).data();
        }
#endif
        bool peek(CSVRow& row) { return records->try_copy_front(row); }
    };
}

TEST_CASE("Bound views borrow input and retain independent decoded fields across refills",
    "[bound_reads][views]") {
    const int mode = GENERATE(0, 1, 2);
    CSVFormat format;
    CSVError config_error;
    REQUIRE(format.try_delimiter(',', config_error));
    format.header_row(0).threading(mode != 0)
        .speculative_parallel_threads(mode == 2 ? 2 : 1).speculative_parallel_min_bytes(0);
    REQUIRE(format.try_chunk_size(internals::CSV_CHUNK_SIZE_FLOOR, config_error));

    std::string input = "plain,quoted,note,extra,quantity\nstart,first,n,e,1\n";
#if CSV_ENABLE_THREADS
    const size_t offset = input.size();
#endif
    input += "borrow,\"quoted\",\"a\"\"b\",\"two\"\"quotes\"\"here\",2\n";
    input += "typed,third,\"keep\"\"this\",x,3\n";
    for (size_t i = 0; i < 500000; ++i)
        input += "later,\"other\",\"x\"\"y\",\"p\"\"q\",4\n";
    input += "discard,\"also\",\"bad\"\"one\",\"bad\"\"two\",oops";

    for_bound_sources(input, format, [&](CSVReader& initial, CSVError& error) {
        csv::string_view plain, quoted, note, extra;
        int quantity = 0;
        auto binding = initial.try_bind_columns(error, plain, quoted, note, extra, quantity);
        REQUIRE_FALSE(error);
        auto moved = std::move(binding);
        {
            // Resume a numeric scan with views in the same source window.
            int id = 0;
            auto numeric = initial.try_bind_columns(error, column(4, id));
            REQUIRE_FALSE(error);
            REQUIRE(initial.try_read_row(numeric, error));
            REQUIRE(id == 1);
            ViewReader reader(std::move(initial));
            REQUIRE(reader.try_read_row(moved, error));
#if CSV_ENABLE_THREADS
            CHECK(plain.data() == reader.source_at(offset));
            CHECK(quoted.data() == reader.source_at(offset + 8));
#endif
            CHECK(note == "a\"b");
            CHECK(extra == "two\"quotes\"here");

            csv_test::bound_reads::TypedNote typed;
            REQUIRE(reader.try_read_row(typed, error));
            CHECK(typed.quantity == 3);
            REQUIRE(reader.try_has_next_row(error));
            CSVRow lookahead;
            REQUIRE(reader.peek(lookahead));
            csv::string_view buffered, decoded;
            auto other = reader.try_bind_columns(error, column(0, buffered), column(2, decoded));
            REQUIRE_FALSE(error);
            REQUIRE(reader.try_read_row(other, error));
            CHECK(buffered.data() == lookahead.try_field(0, error).get_sv().data());
            CHECK(decoded.data() == lookahead.try_field(2, error).get_sv().data());
            lookahead = CSVRow{};

            CSVRow ordinary;
            REQUIRE(reader.try_read_row(ordinary, error));
            REQUIRE(ordinary.try_field(0, error).get_sv() == "later");
            size_t count = 0;
            while (reader.try_read_row(numeric, error)) ++count;
            CHECK(count == 499998);
            REQUIRE(error.code == CSVErrorCode::ConversionFailed);
            CHECK(buffered == "later");
            CHECK(decoded == "x\"y");
            CHECK(typed.note == "keep\"this");
        }
        // Neither the scanner, the queue nor the reader is still alive.
        CHECK(quantity == 2);
        CHECK(plain == "borrow");
        CHECK(quoted == "quoted");
        CHECK(note == "a\"b");
        CHECK(extra == "two\"quotes\"here");
    });
}

TEST_CASE("Unpublished fields cannot overwrite earlier bound views", "[bound_reads][views]") {
    CSVFormat format;
    format.threading(GENERATE(false, true));
    const bool fail = GENERATE(false, true);
    std::string data = "a,b,c,n\n\"a\"\"b\",\"c\"\"d\",keep,9\n";
    if (fail) data += "\"e\"\"f\",\"g\"\"h\",discard,invalid";
    for_bound_sources(data, format, [&](CSVReader& reader, CSVError& error) {
        csv::string_view a, b, c;
        int n = 0;
        auto binding = reader.try_bind_columns(error, a, b, c, n);
        REQUIRE_FALSE(error);
        REQUIRE(reader.try_read_row(binding, error));
        auto moved = std::move(binding);
        const auto previous = c.data();
        CHECK_FALSE(reader.try_read_row(moved, error));
        if (fail) CHECK(error.code == CSVErrorCode::ConversionFailed);
        else CHECK_FALSE(error);
        CHECK(a == "a\"b");
        CHECK(b == "c\"d");
        CHECK(c == "keep");
        CHECK(c.data() == previous);
        CHECK(n == 9);
    });
}


TEST_CASE("Short serial projections retain physical width and publish only complete values", "[bound_reads]") {
    CSVFormat format;
    format.header_row(0).threading(false).variable_columns(VariableColumnPolicy::IGNORE_ROW);
    // Leave a full block after the failure so a scalar tail cannot hide it.
    for_bound_sources("label,skip,id,tail\r\n"
        "first,x,1,a\r\n"
        "\r\n"
        "short,x,2\n"
        "extra,x,3,b,c\n"
        ",x,4,\r\n"
        "kept,x,-5,a\n"
        "bad,x,6x,a\n" + std::string(90, 'z') + ",x,7,a\n",
        format, [](CSVReader& reader, CSVError& error) {
            csv::string_view label;
            int id = 0;
            auto binding = reader.try_bind_columns(error, column(0, label), column(2, id));
            REQUIRE_FALSE(error);
            REQUIRE(reader.try_read_row(binding, error));
            CHECK(label == "first");
            CHECK(id == 1);
            REQUIRE(reader.try_read_row(binding, error));
            CHECK(label.empty());
            CHECK(id == 4);
            REQUIRE(reader.try_read_row(binding, error));
            CHECK(label == "kept");
            CHECK(id == -5);
            const auto previous = label.data();
            CHECK_FALSE(reader.try_read_row(binding, error));
            CHECK(error.code == CSVErrorCode::ConversionFailed);
            CHECK(label.data() == previous);
            CHECK(label == "kept");
            CHECK(id == -5);
        });
}

TEST_CASE("Serial projections can switch to repeated and reordered columns within a block", "[bound_reads]") {
    CSVFormat format;
    format.header_row(0).threading(false);
    for_bound_sources("id,skip,name\n1,x,a\n2,y,b\n3,z,c\n4,w,\"d\"\"e\"\n" + std::string(90, '9') + ",x,end\n",
        format, [](CSVReader& reader, CSVError& error) {
            int id = 0;
            std::string name, copy;
            auto ordered = reader.try_bind_columns(error, column(0, id), column(2, name));
            REQUIRE_FALSE(error);
            auto repeated = reader.try_bind_columns(error, column(2, name), column(0, id), column(2, copy));
            REQUIRE_FALSE(error);
            REQUIRE(reader.try_read_row(ordered, error));
            REQUIRE(reader.try_read_row(ordered, error));
            CHECK(id == 2);
            CHECK(name == "b");
            REQUIRE(reader.try_read_row(repeated, error));
            CHECK(id == 3);
            CHECK(name == "c");
            CHECK(copy == name);
            REQUIRE(reader.try_read_row(ordered, error));
            CHECK(id == 4);
            CHECK(name == "d\"e");
        });
}

TEST_CASE("Bound reads apply width policy to all physical columns", "[bound_reads]") {
    CSVFormat format;
#if CSV_ENABLE_THREADS
    // A complete preview normally runs locally. Force a shared queue too.
    format.threading(GENERATE(false, true)).speculative_parallel_threads(2).speculative_parallel_min_bytes(0);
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

    SECTION("Switching to a binding checks the width of already buffered rows") {
        const auto policy = GENERATE(VariableColumnPolicy::IGNORE_ROW, VariableColumnPolicy::THROW);
        format.variable_columns(policy);
        for_bound_sources(input, format, [&](CSVReader& reader, CSVError& error) {
            CSVRow first;
            REQUIRE(reader.try_read_row(first, error));
            auto binding = reader.try_bind_columns(error, column(0, id), column(2, price));
            REQUIRE_FALSE(error);
            const bool read = reader.try_read_row(binding, error);
            if (policy == VariableColumnPolicy::IGNORE_ROW) {
                REQUIRE(read);
                CHECK(id == 4);
                CHECK(price == 9);
            } else {
                CHECK_FALSE(read);
                CHECK(error.code == CSVErrorCode::RowLengthMismatch);
                CHECK(id == -1);
                CHECK(price == -1);
            }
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
            //! [Reflected trade header override]
            REQUIRE_FALSE(error);
            REQUIRE(reader.try_read_row(binding, error));
            CHECK(trade.id == 12);
            CHECK(trade.price == 8.75);
            CHECK(trade.symbol == "GLD");
        });
}
#endif

TEST_CASE("Bound scalar conversions preserve CSVField values", "[bound_reads]") {
    for_bound_sources("hex,integer,fraction,flag,duration,point,wide\n"
        "  0x2A  ,-16777217,2.0,TrUe,1970-01-02T00:00:00.123Z,1970-01-03T00:00:00Z,3.25\n"
        "-7,19,-1.25,FalSe,1970-01-04T00:00:00Z,1970-01-05T00:00:00Z,-9007199254740991\n",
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
            CHECK(wide == -9007199254740991.0L);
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
    SECTION("Bigint to long double") {
        const auto invalid = GENERATE("9223372036854775808", "-9223372036854775809");
        check_bound_conversion_failure("3.25", invalid, 3.25L, CSVConversionError::Overflow);
    }
    SECTION("Decimal outside the range of double") {
        const auto invalid = GENERATE("1e400", "3.2e-350");
        check_bound_conversion_failure("3.25", invalid, 3.25, CSVConversionError::Overflow);
        check_bound_conversion_failure("3.25", invalid, 3.25L, CSVConversionError::Overflow);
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
    SECTION("Quoted time point followed by an invalid timestamp") {
        using TimePoint = std::chrono::time_point<std::chrono::system_clock, std::chrono::seconds>;
        check_bound_conversion_failure("\"1970-01-02T00:00:00Z\"", "not-a-date",
            TimePoint(std::chrono::seconds(86400)), CSVConversionError::NotANumber);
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
        static const BoundRowSink::Read readers[] = { nullptr };
        return BoundRowSink{columns, readers, nullptr, nullptr, &seen, [](void*) {},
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

    void check_bound_retry(ReadDriver& driver, BoundRowSink& sink, BoundRowObservation& seen,
        const char* expected, size_t offset) {
#if CSV_EXCEPTIONS_ENABLED
        seen.interrupt = true;
        REQUIRE_THROWS_AS(driver.next_bound(internals::CSV_CHUNK_SIZE_FLOOR, sink), InterruptedRow);
        check_bound_observation(seen, expected, offset);
        seen.interrupt = false;
#endif
        seen.field.clear();
        seen.offset = 0;
        REQUIRE(driver.next_bound(internals::CSV_CHUNK_SIZE_FLOOR, sink));
        check_bound_observation(seen, expected, offset);
    }

    void check_bound_driver_resume(ReadDriver& driver, const std::string& input) {
        BoundRowObservation seen;
        const std::vector<size_t> columns{1};
        auto sink = make_observing_sink(columns, seen);

        // Preview consumes the BOM before the first sink call. On retry the
        // driver must preserve both that offset and the next row's boundary.
        REQUIRE(driver.utf8_bom());
        check_bound_retry(driver, sink, seen, "first", 3);
        check_bound_retry(driver, sink, seen, "sec\nond\"", input.find("22,"));
        // Consume the unterminated last row directly through the retained scanner.
        REQUIRE(driver.next_bound(internals::CSV_CHUNK_SIZE_FLOOR, sink));
        check_bound_observation(seen, "last", input.find("33,"));
        CHECK_FALSE(driver.next_bound(internals::CSV_CHUNK_SIZE_FLOOR, sink));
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
    CSVError error;
    REQUIRE(format.try_chunk_size(internals::CSV_CHUNK_SIZE_FLOOR, error));
    const bool split_crlf = GENERATE(false, true);
    std::string input = "\xef\xbb\xbf";
    // Fill the first data window through CR. A throw on the second
    // record must leave the leading LF for the retry to skip again.
    if (split_crlf) input.append(internals::CSV_CHUNK_SIZE_FLOOR - (sizeof("11,first\r") - 1), 'x');
    input += "11,first\r\n22,\"sec\nond\"\"\"\r\n33,last";

#if !defined(__EMSCRIPTEN__)
    SECTION("Memory-mapped file") {
        FileGuard file("tests/data/fake_data/bound_retry.csv");
        {
            std::ofstream out(file.filename, std::ios::binary);
            REQUIRE(out << input);
        }
        ReadDriver driver(std::unique_ptr<internals::Source>(new internals::MmapSource(file.filename)), format);
        check_bound_driver_resume(driver, input);
    }
#endif
    SECTION("Non-seekable stream") {
        NonSeekableStream stream(input);
        ReadDriver driver(std::unique_ptr<internals::Source>(new internals::StreamSource<NonSeekableStream>(stream)), format);
        check_bound_driver_resume(driver, input);
    }
}
