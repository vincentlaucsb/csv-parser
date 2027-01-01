#include <catch2/catch_all.hpp>
#include "internal/csv_row.hpp"
#include "internal/memory/quote_arena.hpp"
#include "internal/parser/core.hpp"

#include <cstdint>
#include <deque>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#if CSV_ENABLE_THREADS
#include <thread>
#endif
#include <type_traits>
#include <vector>

using namespace csv;
using namespace csv::internals;

using csv::internals::memory::RawCSVQuoteArena;

static std::vector<CSVRow> parse_raw_rows(
    const std::string& csv_text,
    const WhitespaceMap& ws_flags = WhitespaceMap()
) {
    std::vector<CSVRow> rows;
    auto chunk = std::make_shared<std::string>(csv_text);

    CSVParserCore<std::vector<CSVRow>> parser(
        internals::make_parse_flags(',', '"'),
        ws_flags
    );
    parser.parse_chunk(*chunk, chunk, rows);
    parser.end_feed();

    return rows;
}

TEMPLATE_TEST_CASE("CSVParserCore stores scalars only for eager rows",
    "[raw_csv_parse][eager_classification]", std::false_type, std::true_type) {
    constexpr bool eager = TestType::value;
    std::vector<CSVRow> rows;
    auto chunk = std::make_shared<std::string>(
        "plain,\"quoted\",\"a\"\"b\", true ,,123,-4.5,1970-01-02T00:00:00.123Z\nnext\n"
    );
    CSVParserCore<std::vector<CSVRow>, eager> parser(
        internals::make_parse_flags(',', '"'), internals::make_ws_flags({ ' ' }));

    parser.parse_chunk(*chunk, chunk, rows);
    parser.end_feed();
    REQUIRE(rows.size() == 2);
    REQUIRE(rows[0].size() == 8);
    REQUIRE(rows[1].size() == 1);

    // Both rows fit in the first block. Lazy conversion returns the same
    // values, so check the space between their payloads as well.
    const auto last = rows[0][7].get_sv();
    const auto end = reinterpret_cast<std::uintptr_t>(last.data()) + last.size();
    const auto next = reinterpret_cast<std::uintptr_t>(rows[1][0].get_sv().data());
    const size_t scalar_bytes = eager ? rows[0].size() * sizeof(CSVFieldScalar) : 0;
    CHECK(next == end + scalar_bytes + Packed::header(rows[1].size()));

    REQUIRE(rows[0][5].type() == DataType::CSV_INT8);
    REQUIRE(rows[0][0].get<std::string>() == "plain");
    REQUIRE(rows[0][1].get<std::string>() == "quoted");
    REQUIRE(rows[0][2].get<std::string>() == "a\"b");
    REQUIRE(rows[0][3].get<bool>());
    REQUIRE(rows[0][4].is_null());
    REQUIRE(rows[0][5].get<int>() == 123);
    REQUIRE(rows[0][6].get<double>() == Catch::Approx(-4.5));
    REQUIRE(rows[0][7].is_timestamp());
}

TEST_CASE("Basic CSV Parse Test", "[raw_csv_parse]") {
    auto rows = parse_raw_rows("A,B,C\r\n"
        "123,234,345\r\n"
        "1,2,3\r\n"
        "1,2,3");

    REQUIRE(rows.size() == 4);
    REQUIRE(rows[0][0] == "A");
    REQUIRE(rows[0][1] == "B");
    REQUIRE(rows[0][2] == "C");
    REQUIRE(rows[0].size() == 3);

    REQUIRE(rows[1][0] == "123");
    REQUIRE(rows[1][1] == "234");
    REQUIRE(rows[1][2] == "345");
    REQUIRE(rows[1].size() == 3);

    REQUIRE(rows[2][0] == "1");
    REQUIRE(rows[2][1] == "2");
    REQUIRE(rows[2][2] == "3");
    REQUIRE(rows[2].size() == 3);

    REQUIRE(rows[3][0] == "1");
    REQUIRE(rows[3][1] == "2");
    REQUIRE(rows[3][2] == "3");
    REQUIRE(rows[3].size() == 3);
}

TEST_CASE("Raw parser can emit rows into a vector sink", "[raw_csv_parse]") {
    auto chunk = std::make_shared<std::string>(
        "A,B,C\n"
        "1,2,3\n"
        "4,5,6\n"
    );

    std::vector<CSVRow> parsed_rows;
    CSVParserCore<std::vector<CSVRow>> parser(
        internals::make_parse_flags(',', '"'),
        internals::WhitespaceMap()
    );

    parser.parse_chunk(*chunk, chunk, parsed_rows);
    parser.end_feed();

    REQUIRE(parsed_rows.size() == 3);
    REQUIRE(parsed_rows[0][0] == "A");
    REQUIRE(parsed_rows[1][1] == "2");
    REQUIRE(parsed_rows[2][2] == "6");
}

TEST_CASE("Bounded scanner stops at complete record boundaries", "[raw_csv_parse][parser_core]") {
    auto chunk = std::make_shared<std::string>("A,B\r\n1,\"two\n\"\"lines\"\r\n3,");
    std::vector<CSVRow> rows;
    CSVParserCore<std::vector<CSVRow>> parser(make_parse_flags(',', '"'), WhitespaceMap());

    const ParserChunkOptions options(ParserDFAState{}, 100);
    const auto empty = parser.parse_prefix(*chunk, chunk, rows, options, 0, true);
    REQUIRE(empty.complete_prefix_length == 0);
    REQUIRE(empty.first_row_raw_end == ParserChunkResult::no_row);
    REQUIRE(rows.empty());

    csv::string_view remaining(*chunk);
    const auto header = parser.parse_prefix(remaining, chunk, rows, options, 1, true);
    REQUIRE(header.complete_prefix_length == 5);
    REQUIRE(header.first_row_raw_end == 3);
    REQUIRE(rows.size() == 1);
    REQUIRE(rows.back()[1] == "B");

    remaining.remove_prefix(header.complete_prefix_length);
    const size_t quoted_offset = options.source_start + header.complete_prefix_length;
    const auto quoted = parser.parse_prefix(
        remaining, chunk, rows, ParserChunkOptions({}, quoted_offset), 1, true);
    REQUIRE(quoted.complete_prefix_length == remaining.size() - 2);
    REQUIRE(quoted.first_row_raw_end == quoted.complete_prefix_length - 2);
    REQUIRE(rows.size() == 2);
    REQUIRE(rows.back().byte_offset() == 105);
    REQUIRE(rows.back()[1] == "two\n\"lines");

    remaining.remove_prefix(quoted.complete_prefix_length);
    const size_t eof_offset = quoted_offset + quoted.complete_prefix_length;
    const auto eof = parser.parse_prefix(
        remaining, chunk, rows, ParserChunkOptions({}, eof_offset), 1, true);
    REQUIRE(eof.complete_prefix_length == remaining.size());
    REQUIRE(eof.first_row_raw_end == remaining.size());
    REQUIRE(rows.size() == 3);
    REQUIRE(rows.back().size() == 2);
    REQUIRE(rows.back()[0] == "3");
    REQUIRE(rows.back()[1] == "");
}

TEST_CASE("A discard sink receives complete rows and the EOF tail", "[raw_csv_parse][parser_core][policy]") {
    struct Discard {
        size_t count = 0;
        void push_back(CSVRow&&) { ++count; }
    } sink;
    CSVParserCore<Discard> parser(make_parse_flags(',', '"'), WhitespaceMap());
    const auto result = parser.parse_chunk("A,B\n\n1,2", {}, sink);
    CHECK(result.complete_prefix_length == 5);
    CHECK(sink.count == 2);
    parser.end_feed();
    CHECK(sink.count == 3);
}

TEST_CASE("Quote storage keeps published spans stable through the last byte", "[raw_csv_parse][realized_quotes]") {
    const size_t later = CSV_CHUNK_SIZE_DEFAULT + 1;
    RawCSVQuoteArena arena(3 + later);
    char* first = arena.allocate_contiguous(3);
    std::copy_n("a\"b", 3, first);
    const csv::string_view early(first, 3);
    CHECK(arena.allocate_contiguous(0) == first + 3);
    char* tail = arena.allocate_contiguous(later);
    REQUIRE(tail == first + 3);
    std::fill_n(tail, later, 'x');
    CHECK(tail[later - 1] == 'x');
    CHECK(arena.size() == 3 + later);
    CHECK(early == "a\"b");
}

#if CSV_ENABLE_THREADS
TEST_CASE("Quote readers use published ranges while a producer fills the tail", "[raw_csv_parse][realized_quotes]") {
    const size_t fields = 500000;
    RawCSVQuoteArena arena(3 + fields * 24);
    char* first = arena.allocate_contiguous(3);
    std::copy_n("a\"b", 3, first);
    const csv::string_view early(first, 3);
    // Start after publication and read the retained span without locking.
    // Reading the producer cursor before the join would introduce a race.
    std::thread producer([&] {
        for (size_t i = 0; i < fields; ++i) {
            std::fill_n(arena.allocate_contiguous(24), 24, static_cast<char>('a' + i % 26));
        }
    });
    // Keep the reads inside the loop even under optimization.
    const volatile char* bytes = early.data();
    bool stable = true;
    for (size_t i = 0; i < fields; ++i) {
        if (bytes[0] != 'a' || bytes[1] != '"' || bytes[2] != 'b') stable = false;
    }
    producer.join();
    CHECK(stable);
    CHECK(early == "a\"b");
    CHECK(arena.size() == 3 + fields * 24);
}
#endif

TEST_CASE("CSVParserCore default policies emit CSVRow output", "[raw_csv_parse][parser_core][policy]") {
    CSVParserCore<std::vector<CSVRow>> parser(
        internals::make_parse_flags(',', '"'),
        internals::WhitespaceMap()
    );
    std::vector<CSVRow> parsed_rows;

    auto chunk = std::make_shared<std::string>(
        "A,B\n"
        "1,2\n"
    );

    const auto result = parser.parse_chunk(*chunk, chunk, parsed_rows);

    REQUIRE(result.complete_prefix_length == chunk->size());
    REQUIRE(parsed_rows.size() == 2);
    REQUIRE(parsed_rows[0][0] == "A");
    REQUIRE(parsed_rows[0][1] == "B");
    REQUIRE(parsed_rows[1][0] == "1");
    REQUIRE(parsed_rows[1][1] == "2");
}

#if CSV_ENABLE_THREADS
TEST_CASE("Row collection inspect peeks queued rows from synchronized snapshot", "[raw_csv_parse][row_deque]") {
    auto parsed_rows = parse_raw_rows(
        "A,B\n"
        "1,2\n"
    );
    RowCollection rows;
    rows.push_back(std::move(parsed_rows[0]));
    rows.push_back(std::move(parsed_rows[1]));

    rows.inspect([](const std::vector<CSVRow>& queued) {
        REQUIRE(queued.size() == 2);
        REQUIRE(queued[0][0] == "A");
        REQUIRE(queued[1][1] == "2");
    });

    REQUIRE(rows.size() == 2);
}

TEST_CASE("Detaching singletons respects the limit and stops before a whole batch", "[raw_csv_parse][row_deque]") {
    RowCollection rows;
    auto singles = parse_raw_rows("1,a\n2,b\n3,c\n4,d\n");
    for (auto& row : singles) rows.push_back(std::move(row));
    rows.append_rows(parse_raw_rows("5,e\n6,f\n"));

    std::vector<CSVRow> batch;
    size_t index = 0;
    REQUIRE_FALSE(rows.detach_front_batch(batch, index, 2));
    REQUIRE(index == 0);
    REQUIRE(batch.size() == 2);
    CHECK(batch[0][0] == "1");
    CHECK(batch[1][1] == "b");
    CHECK(rows.size() == 4);

    REQUIRE_FALSE(rows.detach_front_batch(batch, index, 4));
    REQUIRE(batch.size() == 2);
    CHECK(batch[0][0] == "3");
    CHECK(batch[1][1] == "d");
    CHECK(rows.size() == 2);

    REQUIRE(rows.detach_front_batch(batch, index, 4));
    REQUIRE(batch.size() == 2);
    CHECK(batch[0][0] == "5");
    CHECK(batch[1][1] == "f");
    CHECK(rows.empty());
}
#endif

TEST_CASE("Row collection try_copy_front does not consume the front row", "[raw_csv_parse][row_deque]") {
    auto parsed_rows = parse_raw_rows(
        "A,B\n"
        "1,2\n"
    );
    RowCollection rows;
    CSVRow peeked;

    REQUIRE_FALSE(rows.try_copy_front(peeked));
    rows.append_rows(std::move(parsed_rows));

    REQUIRE(rows.try_copy_front(peeked));
    REQUIRE(peeked[0] == "A");
    REQUIRE(rows.size() == 2);
    REQUIRE(rows.try_copy_front(peeked));
    REQUIRE(peeked[0] == "A");
    REQUIRE(rows.size() == 2);
    REQUIRE(rows.pop_front()[0] == "A");

    REQUIRE(rows.try_copy_front(peeked));
    REQUIRE(peeked[0] == "1");
    REQUIRE(rows.size() == 1);
}

TEST_CASE("Row collection append_rows preserves order and ignores empty batches", "[raw_csv_parse][row_deque]") {
    auto parsed_rows = parse_raw_rows(
        "A,B\n"
        "1,2\n"
        "3,4\n"
    );
    RowCollection rows;

    rows.append_rows(std::vector<CSVRow>());
    REQUIRE(rows.empty());
    REQUIRE(rows.size() == 0);

    rows.append_rows(std::move(parsed_rows));

#if CSV_ENABLE_THREADS
    rows.inspect([](const std::vector<CSVRow>& queued) {
        REQUIRE(queued.size() == 3);
        REQUIRE(queued[0][0] == "A");
        REQUIRE(queued[1][0] == "1");
        REQUIRE(queued[2][1] == "4");
    });
#endif

    REQUIRE_FALSE(rows.empty());
    REQUIRE(rows.pop_front()[0] == "A");
    REQUIRE(rows.pop_front()[0] == "1");
    REQUIRE(rows.pop_front()[0] == "3");
    REQUIRE(rows.empty());
}

TEST_CASE("Row collection pop_front and drain_front cross batch boundaries", "[raw_csv_parse][row_deque]") {
    auto first_batch = parse_raw_rows(
        "A,B\n"
        "1,2\n"
    );
    auto second_batch = parse_raw_rows(
        "3,4\n"
        "5,6\n"
    );

    RowCollection rows;
    rows.append_rows(std::move(first_batch));
    rows.append_rows(std::move(second_batch));
    REQUIRE(rows.size() == 4);

    REQUIRE(rows.pop_front()[0] == "A");
    REQUIRE(rows.size() == 3);

    std::vector<CSVRow> drained;
    const size_t drained_count = rows.drain_front(drained, 3);

    REQUIRE(drained_count == 3);
    REQUIRE(drained.size() == 3);
    REQUIRE(drained[0][0] == "1");
    REQUIRE(drained[1][0] == "3");
    REQUIRE(drained[2][0] == "5");
    REQUIRE(rows.empty());
}

TEST_CASE("Row collection drain_front preserves partial batch remainders", "[raw_csv_parse][row_deque]") {
    auto first_batch = parse_raw_rows(
        "A,B\n"
        "1,2\n"
        "3,4\n"
    );
    auto second_batch = parse_raw_rows(
        "5,6\n"
        "7,8\n"
    );

    RowCollection rows;
    rows.append_rows(std::move(first_batch));
    rows.append_rows(std::move(second_batch));

    std::vector<CSVRow> drained;
    REQUIRE(rows.drain_front(drained, 0) == 0);
    REQUIRE(rows.size() == 5);

    REQUIRE(rows.drain_front(drained, 2) == 2);
    REQUIRE(drained.size() == 2);
    REQUIRE(drained[0][0] == "A");
    REQUIRE(drained[1][0] == "1");
    REQUIRE(rows.size() == 3);

#if CSV_ENABLE_THREADS
    rows.inspect([](const std::vector<CSVRow>& queued) {
        REQUIRE(queued.size() == 3);
        REQUIRE(queued[0][0] == "3");
        REQUIRE(queued[1][0] == "5");
        REQUIRE(queued[2][0] == "7");
    });
#endif

    std::vector<CSVRow> rest;
    REQUIRE(rows.drain_front(rest, 10) == 3);
    REQUIRE(rest.size() == 3);
    REQUIRE(rest[0][0] == "3");
    REQUIRE(rest[1][0] == "5");
    REQUIRE(rest[2][0] == "7");
    REQUIRE(rows.empty());
}

TEST_CASE("Raw parser can parse a caller-owned chunk directly", "[raw_csv_parse]") {
    std::vector<CSVRow> parsed_rows;

    CSVParserCore<std::vector<CSVRow>> parser(
        internals::make_parse_flags(',', '"'),
        internals::WhitespaceMap()
    );

    auto chunk = std::make_shared<std::string>(
        "left,right\n"
        "\"a,b\",2\n"
    );

    const auto result = parser.parse_chunk(*chunk, chunk, parsed_rows);

    REQUIRE(result.complete_prefix_length == chunk->size());
    REQUIRE_FALSE(result.ending_state.quote_escape);
    REQUIRE_FALSE(result.ending_state.pending_quote);
    REQUIRE(parsed_rows.size() == 2);
    std::weak_ptr<std::string> source = chunk;
    parser.release_chunk();
    chunk.reset();
    REQUIRE(source.expired());
    REQUIRE(parsed_rows[0][0] == "left");
    REQUIRE(parsed_rows[1][0] == "a,b");
    REQUIRE(parsed_rows[1][1] == "2");
}

TEST_CASE("CSVRow raw_length uses record boundaries rather than newline search", "[raw_csv_parse]") {
    std::vector<CSVRow> parsed_rows;

    CSVParserCore<std::vector<CSVRow>> parser(
        internals::make_parse_flags(',', '"'),
        internals::WhitespaceMap()
    );

    auto chunk = std::make_shared<std::string>(
        "id,text,status\r\n"
        "1,\"hello\nworld\",ok\r\n"
        "2,plain,ok\r\n"
    );

    const auto result = parser.parse_chunk(*chunk, chunk, parsed_rows);

    REQUIRE(result.complete_prefix_length == chunk->size());
    REQUIRE(parsed_rows.size() == 3);
    REQUIRE(parsed_rows[0].raw_length() == sizeof("id,text,status") - 1);
    REQUIRE(parsed_rows[1].raw_length() == sizeof("1,\"hello\nworld\",ok") - 1);
    REQUIRE(parsed_rows[2].raw_length() == sizeof("2,plain,ok") - 1);
}

TEST_CASE("Test Quote Escapes", "[test_parse_quote_escape]") {
    auto rows = parse_raw_rows(""
        "\"A\",\"B\",\"C\"\r\n"   // Quoted fields w/ no escapes
        "123,\"234,345\",456\r\n" // Escaped comma
        "1,\"2\"\"3\",4\r\n"      // Escaped quote
        "1,\"23\"\"34\",5\r\n"      // Another escaped quote
        "1,\"\",2\r\n");           // Empty Field

    REQUIRE(rows.size() == 5);
    REQUIRE(rows[0][0] == "A");
    REQUIRE(rows[0][1] == "B");
    REQUIRE(rows[0][2] == "C");
    REQUIRE(rows[0].size() == 3);

    REQUIRE(rows[1][0] == "123");
    REQUIRE(rows[1][1] == "234,345");
    REQUIRE(rows[1][2] == "456");
    REQUIRE(rows[1].size() == 3);

    REQUIRE(rows[2][0] == "1");
    REQUIRE(rows[2][1] == "2\"3");
    REQUIRE(rows[2][2] == "4");
    REQUIRE(rows[2].size() == 3);

    REQUIRE(rows[3][0] == "1");
    REQUIRE(rows[3][1] == "23\"34");
    REQUIRE(rows[3][2] == "5");
    REQUIRE(rows[3].size() == 3);

    REQUIRE(rows[4][0] == "1");
    REQUIRE(rows[4][1] == "");
    REQUIRE(rows[4][2] == "2");
    REQUIRE(rows[4].size() == 3);
}

TEST_CASE("Parser DFA state can be seeded and reported", "[raw_csv_parse][dfa_state]") {
    CSVParserCore<std::vector<CSVRow>> parser(make_parse_flags(',', '"'), WhitespaceMap());
    std::vector<CSVRow> rows;

    SECTION("Reports unfinished quoted field at chunk end") {
        auto chunk = std::make_shared<std::string>("A,\"unfinished");
        const auto result = parser.parse_chunk(*chunk, chunk, rows, ParserChunkOptions{});
        CHECK(result.complete_prefix_length == 0);
        CHECK(result.ending_state.quote_escape);
        CHECK_FALSE(result.ending_state.pending_quote);
        REQUIRE(rows.empty());

        // Only EOF commits the unterminated record.
        parser.end_feed();
        REQUIRE(rows.size() == 1);
        REQUIRE(rows[0].size() == 2);
        CHECK(rows[0][0] == "A");
        CHECK(rows[0][1] == "unfinished");
    }

    SECTION("Reports pending quote when chunk ends on quoted-field quote") {
        auto chunk = std::make_shared<std::string>("\"abc\"z\n");
        const csv::string_view prefix(chunk->data(), 5);
        const auto result = parser.parse_chunk(prefix, chunk, rows, ParserChunkOptions{});
        CHECK(result.complete_prefix_length == 0);
        CHECK(result.ending_state.quote_escape);
        CHECK(result.ending_state.pending_quote);
        CHECK(rows.empty());
    }

    SECTION("A split CRLF consumes only the first LF at the next source offset") {
        const auto first = parser.parse_chunk("a,b\r", {}, rows, ParserChunkOptions({}, 100));
        REQUIRE(first.ending_state.pending_linefeed);
        REQUIRE(first.complete_prefix_length == 4);
        const auto second = parser.parse_chunk("\n\nc,d\n", {}, rows,
            ParserChunkOptions(first.ending_state, 100 + first.complete_prefix_length));
        CHECK(second.initial_state.pending_linefeed);
        CHECK_FALSE(second.ending_state.pending_linefeed);
        CHECK(second.complete_prefix_length == 6);
        REQUIRE(rows.size() == 3);
        CHECK(rows[0].byte_offset() == 100);
        CHECK(rows[1].size() == 0);
        CHECK(rows[2].byte_offset() == 106);
        CHECK(rows[2][1] == "d");
    }

    SECTION("Seeded quoted state treats the initial newline as field content") {
        auto chunk = std::make_shared<std::string>("alpha\nbeta\",tail\n");
        const ParserChunkOptions options(ParserDFAState{true});
        const auto result = parser.parse_chunk(*chunk, chunk, rows, options);
        CHECK(result.initial_state.quote_escape);
        CHECK(result.complete_prefix_length == chunk->size());
        CHECK_FALSE(result.ending_state.quote_escape);
        CHECK_FALSE(result.ending_state.pending_quote);
        REQUIRE(rows.size() == 1);
        REQUIRE(rows[0].size() == 2);
        CHECK(rows[0][0] == "alpha\nbeta");
        CHECK(rows[0][1] == "tail");
    }
}

inline std::vector<std::string> make_whitespace_test_cases() {
    std::vector<std::string> test_cases = {};
    std::stringstream ss;

    ss << "1, two,3" << std::endl
        << "4, ,5" << std::endl
        << " ,6, " << std::endl
        << "7,8,9 " << std::endl;
    test_cases.push_back(ss.str());
    ss.clear();

    // Lots of Whitespace
    ss << "1, two,3" << std::endl
        << "4,                    ,5" << std::endl
        << "         ,6,       " << std::endl
        << "7,8,9 " << std::endl;
    test_cases.push_back(ss.str());
    ss.clear();

    // Same as above but there's whitespace around 6
    ss << "1, two,3" << std::endl
        << "4,                    ,5" << std::endl
        << "         , 6 ,       " << std::endl
        << "7,8,9 " << std::endl;
    test_cases.push_back(ss.str());
    ss.clear();

    // Tabs
    ss << "1, two,3" << std::endl
        << "4, \t ,5" << std::endl
        << "\t\t\t\t\t ,6, \t " << std::endl
        << "7,8,9 " << std::endl;
    test_cases.push_back(ss.str());
    ss.clear();

    return test_cases;
}

TEST_CASE("Test Parser Whitespace Trimming", "[test_csv_trim]") {
    auto row_str = GENERATE(as<std::string> {},
        "A,B,C\r\n" // Header row
        "123,\"234\n,345\",456\r\n",

        // Random spaces
        "A,B,C\r\n"
        "   123,\"234\n,345\",    456\r\n",

        // Random spaces + tabs
        "A,B,C\r\n"
        "\t\t   123,\"234\n,345\",    456\r\n",

        // Spaces in quote escaped field
        "A,B,C\r\n"
        "\t\t   123,\"   234\n,345  \t\",    456\r\n",

        // Spaces in one header column
        "A,B,        C\r\n"
        "123,\"234\n,345\",456\r\n",

        // Random spaces + tabs in header
        "\t A,  B\t,     C\r\n"
        "123,\"234\n,345\",456\r\n",

        // Random spaces in header + data
        "A,B,        C\r\n"
        "123,\"234\n,345\",  456\r\n"
    );

    SECTION("Parse Test") {
        using namespace std;

        auto rows = parse_raw_rows(
            row_str,
            internals::make_ws_flags({ ' ', '\t' })
        );

        auto header = rows[0];
        REQUIRE(vector<string>(header) == vector<string>(
            { "A", "B", "C" }));

        auto row = rows[1];
        REQUIRE(vector<string>(row) ==
            vector<string>({ "123", "234\n,345", "456" }));
        REQUIRE(row[0] == "123");
        REQUIRE(row[1] == "234\n,345");
        REQUIRE(row[2] == "456");
    }
}

TEST_CASE("Test Parser Whitespace Trimming w/ Empty Fields", "[test_raw_ws_trim]") {
    auto csv_string = GENERATE(from_range(make_whitespace_test_cases()));

    SECTION("Parse Test") {
        auto rows = parse_raw_rows(
            csv_string,
            internals::make_ws_flags({ ' ', '\t' })
        );

        size_t row_no = 0;
        for (auto& row : rows) {
            switch (row_no) {
            case 0:
                REQUIRE(row[0].get<uint32_t>() == 1);
                REQUIRE(row[1].get<std::string>() == "two");
                REQUIRE(row[2].get<uint32_t>() == 3);
                break;

            case 1:
                REQUIRE(row[0].get<uint32_t>() == 4);
                REQUIRE(row[1].is_null());
                REQUIRE(row[2].get<uint32_t>() == 5);
                break;

            case 2:
                REQUIRE(row[0].is_null());
                REQUIRE(row[1].get<uint32_t>() == 6);
                REQUIRE(row[2].is_null());
                break;

            case 3:
                REQUIRE(row[0].get<uint32_t>() == 7);
                REQUIRE(row[1].get<uint32_t>() == 8);
                REQUIRE(row[2].get<uint32_t>() == 9);
                break;
            }

            row_no++;
        }
    }
}
