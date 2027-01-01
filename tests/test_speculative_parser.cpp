#include <catch2/catch_all.hpp>
#include "internal/csv_row.hpp"
#include "internal/parser/callback_batch.hpp"
#include "internal/parser/driver.hpp"
#include "internal/source/mmap.hpp"
#include "internal/source/stream.hpp"
#include "internal/speculative/parallel_parser.hpp"
#include "internal/speculative/scanner.hpp"
#include "internal/speculative/validator.hpp"
#include "shared/file_guard.hpp"

#include <cfenv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <fstream>
#include <limits>
#include <sstream>

using namespace csv;
using namespace csv::internals;
using namespace csv::internals::parser;
using namespace csv::internals::speculative;

#if CSV_ENABLE_THREADS
TEST_CASE("Speculative scanner classifies obvious outside chunks", "[raw_csv_parse][speculative]") {
    SpeculativeScanner scanner(internals::make_parse_flags(',', '"'));
    const std::string chunk =
        "a,b,c\n"
        "1,2,3\n";

    const auto speculation = scanner.speculate(3, 4096, chunk);

    REQUIRE(speculation.sequence_number == 3);
    REQUIRE(speculation.offset == 4096);
    REQUIRE(speculation.length == chunk.size());
    REQUIRE(speculation.prefix_length == chunk.size());
    REQUIRE_FALSE(speculation.assumed_start_state.quote_escape);
    REQUIRE_FALSE(speculation.assumed_start_state.pending_quote);
    REQUIRE_FALSE(speculation.ambiguous);
    REQUIRE(speculation.outside_scan.records_seen == 2);
    REQUIRE(speculation.inside_scan.records_seen == 0);
}

TEST_CASE("Speculative scanner uses quote-boundary evidence before probability", "[raw_csv_parse][speculative]") {
    SpeculativeScanner scanner(internals::make_parse_flags(',', '"'));
    const std::string chunk =
        "continued text\n"
        "still quoted\",tail\n";

    const auto speculation = scanner.speculate(4, 8192, chunk);

    REQUIRE(speculation.assumed_start_state.quote_escape);
    REQUIRE_FALSE(speculation.ambiguous);
    REQUIRE_FALSE(speculation.used_probability_model);
    REQUIRE(speculation.outside_scan.records_seen > 0);
    REQUIRE(speculation.inside_scan.records_seen > 0);
}

TEST_CASE("Speculative scanner leaves ordinary quoted rows unquoted", "[raw_csv_parse][speculative]") {
    SpeculativeScanner scanner(internals::make_parse_flags(',', '"'));
    const std::string chunk =
        "a,\"b,c\"\n"
        "1,2\n";

    const auto speculation = scanner.speculate(5, 16384, chunk);

    REQUIRE_FALSE(speculation.assumed_start_state.quote_escape);
    REQUIRE_FALSE(speculation.ambiguous);
    REQUIRE_FALSE(speculation.used_probability_model);
    REQUIRE(speculation.outside_scan.first_quote_open < speculation.inside_scan.first_quote_close);
}

TEST_CASE("Speculative scanner uses probability model for unresolved embedded-quote ambiguity", "[raw_csv_parse][speculative]") {
    SpeculativeScanner scanner(internals::make_parse_flags(',', '"'));
    const std::string chunk =
        "ab\"c\n"
        "d\"ef\n"
        "gh\n";

    const auto speculation = scanner.speculate(6, 32768, chunk);

    REQUIRE(speculation.ambiguous);
    REQUIRE(speculation.used_probability_model);
    REQUIRE_FALSE(speculation.used_record_size_heuristic);
    REQUIRE(speculation.quoted_start_odds < 1);
    REQUIRE_FALSE(speculation.assumed_start_state.quote_escape);
}

TEST_CASE("Speculative scanner probability model can choose a quoted start", "[raw_csv_parse][speculative]") {
    SpeculativeScanner scanner(internals::make_parse_flags(',', '"'));
    const std::string chunk = "\",";

    const auto speculation = scanner.speculate(8, 4096, chunk);

    REQUIRE(speculation.ambiguous);
    REQUIRE(speculation.used_probability_model);
    REQUIRE_FALSE(speculation.used_record_size_heuristic);
    REQUIRE(speculation.quoted_start_odds > 1);
    REQUIRE(speculation.assumed_start_state.quote_escape);
}

TEST_CASE("Speculative scanner falls back to record-size heuristic when odds tie", "[raw_csv_parse][speculative]") {
    SpeculativeScanner scanner(internals::make_parse_flags(',', '"'));
    const std::string chunk = ",\",";

    const auto speculation = scanner.speculate(9, 8192, chunk);

    REQUIRE(speculation.ambiguous);
    REQUIRE_FALSE(speculation.used_probability_model);
    REQUIRE(speculation.used_record_size_heuristic);
    REQUIRE_FALSE(speculation.assumed_start_state.quote_escape);

    SpeculativeParseDiagnostics diagnostics;
    observe_speculation(diagnostics, speculation);
    REQUIRE(diagnostics.chunks == 1);
    REQUIRE(diagnostics.ambiguous_chunks == 1);
    REQUIRE(diagnostics.record_size_heuristic_chunks == 1);
    REQUIRE(diagnostics.assumed_unquoted_chunks == 1);
}

TEST_CASE("Speculative scanner record-size heuristic can choose a quoted start", "[raw_csv_parse][speculative]") {
    SpeculativeScanner scanner(internals::make_parse_flags(',', '"'));
    const std::string chunk = "\"\n\"\n";

    const auto speculation = scanner.speculate(10, 12288, chunk);

    REQUIRE(speculation.ambiguous);
    REQUIRE_FALSE(speculation.used_probability_model);
    REQUIRE(speculation.used_record_size_heuristic);
    REQUIRE(speculation.assumed_start_state.quote_escape);
}

TEST_CASE("Speculative scanner preserves escaped quote pairs in quoted interpretation", "[raw_csv_parse][speculative]") {
    SpeculativeScanner scanner(internals::make_parse_flags(',', '"'));
    const std::string chunk = "continued \"\"quoted\"\" text\",tail\n";
    const size_t closing_quote = chunk.find("\",tail");

    const auto speculation = scanner.speculate(7, 65536, chunk);

    REQUIRE(speculation.inside_scan.first_quote_close == closing_quote);
    REQUIRE(speculation.inside_scan.records_seen == 1);
    REQUIRE_FALSE(speculation.inside_scan.ending_state.quote_escape);
}

TEST_CASE("Quoted start odds have known roots for balanced scans", "[speculative][probability]") {
    PrefixScanResult outside, inside;
    outside.total_states = inside.total_states = 2;
    outside.unquoted_states = inside.unquoted_states = 1;

    // For equal unquoted fractions of 1/2, the two roots are -1 and
    // the likelihood ratio. Swapping the evidence inverts the odds.
    const long double log_half = std::log(0.5L);
    CHECK(quoted_odds_from_probability_model(outside, inside) == 1);
    inside.log_other_start_valid_probability = log_half;
    CHECK(std::fabs(quoted_odds_from_probability_model(outside, inside) - 0.5L) < 1e-12L);
    CHECK(std::fabs(quoted_odds_from_probability_model(inside, outside) - 2) < 1e-12L);
}

TEST_CASE("The odds model handles a missing quadratic or constant term", "[speculative][probability]") {
    // Supply independent fractions directly. The scanner ordinarily
    // samples complementary fractions from a single quote-parity pass.
    struct Sample {
        size_t outside_unquoted;
        size_t inside_unquoted;
        long double expected;
    };
    const auto sample = GENERATE(
        Sample{3, 0, 0.5L}, // x / 4 - 1 / 8 = 0
        Sample{4, 4, 0.L}   // x^2 + x = 0
    );
    PrefixScanResult outside, inside;
    outside.total_states = inside.total_states = 4;
    outside.unquoted_states = sample.outside_unquoted;
    inside.unquoted_states = sample.inside_unquoted;
    inside.log_other_start_valid_probability = std::log(0.5L);
    CHECK(std::fabs(quoted_odds_from_probability_model(outside, inside) - sample.expected) < 1e-12L);
}

TEST_CASE("The log likelihood cutoffs are strict", "[speculative][probability]") {
    // At opposite extremes of the unquoted fraction, the positive root
    // is the square root of the likelihood ratio, even at the cutoffs.
    PrefixScanResult outside, inside;
    outside.total_states = inside.total_states = inside.unquoted_states = 1;
    const auto odds = [&](long double log_ratio) {
        outside.log_other_start_valid_probability = log_ratio > 0 ? -log_ratio : 0;
        inside.log_other_start_valid_probability = log_ratio < 0 ? log_ratio : 0;
        return quoted_odds_from_probability_model(outside, inside);
    };
    const auto infinity = std::numeric_limits<long double>::infinity();
    CHECK(odds(-infinity) == 0);
    CHECK(odds(-65) == 0);
    CHECK(std::fabs(odds(-64) / std::exp(-32.L) - 1) < 1e-12L);
    CHECK(std::fabs(odds(64) / std::exp(32.L) - 1) < 1e-12L);
    CHECK(odds(65) == infinity);
    CHECK(odds(infinity) == infinity);
}

TEST_CASE("Speculative prefix boundaries preserve the quote state", "[speculative][scanner]") {
    const auto flags = make_parse_flags(',', '"');

    SECTION("Zero split size produces no slices") {
        CHECK(make_speculative_parse_chunks("a,b\n", {}, 0, SpeculativeScanner(flags)).empty());
    }
    SECTION("The closing quote is the last sampled byte") {
        const auto result = SpeculativeScanner(flags, 4).speculate(1, 3, "end\"x");
        CHECK(result.inside_scan.first_quote_close == 3);
        CHECK(result.assumed_start_state.quote_escape);
        CHECK_FALSE(result.ambiguous);
        CHECK_FALSE(result.used_probability_model);
    }
    SECTION("A closing quote precedes a lone CR and a second row ends in CRLF") {
        const auto result = SpeculativeScanner(flags).speculate(1, 3, "x\"\ry\r\n");
        CHECK(result.inside_scan.first_quote_close == 1);
        CHECK(result.inside_scan.first_record_end == 3);
        CHECK(result.inside_scan.records_seen == 2);
        CHECK(result.inside_scan.max_record_length == 3);
        CHECK(result.assumed_start_state.quote_escape);
        CHECK_FALSE(result.ambiguous);
    }
    SECTION("Empty and separator-only samples leave both coefficients zero") {
        const auto input = GENERATE(as<std::string>{}, "", ",");
        const auto result = SpeculativeScanner(flags).speculate(1, 3, input);
        CHECK(unquoted_ratio(result.outside_scan) == 1);
        CHECK(unquoted_ratio(result.inside_scan) == 0);
        CHECK(result.used_probability_model);
        CHECK(result.quoted_start_odds == 0);
        CHECK_FALSE(result.assumed_start_state.quote_escape);
    }
    SECTION("A nonempty unquoted sample gives a linear equation") {
        const auto result = SpeculativeScanner(flags).speculate(1, 3, "a,b");
        CHECK(result.used_probability_model);
        CHECK(result.quoted_start_odds == 0);
        CHECK_FALSE(result.assumed_start_state.quote_escape);
    }
    SECTION("Neither interpretation has a possible separator") {
#if defined(FE_INVALID)
        std::fenv_t environment;
        REQUIRE(std::feholdexcept(&environment) == 0);
#endif
        const auto result = SpeculativeScanner(flags).speculate(1, 3, "a\"b");
#if defined(FE_INVALID)
        const int invalid = std::fetestexcept(FE_INVALID);
        REQUIRE(std::fesetenv(&environment) == 0);
        CHECK(invalid == 0);
#endif
        CHECK(result.used_probability_model);
        CHECK_FALSE(result.used_record_size_heuristic);
        CHECK(result.quoted_start_odds == 0);
        CHECK_FALSE(result.assumed_start_state.quote_escape);
    }
}

TEST_CASE("Near ties use record size on both sides of even odds", "[speculative][probability]") {
    // These samples differ by about 1 / count from even odds. Bracket
    // the one-in-a-million tolerance without depending on exact rounding.
    const size_t count = GENERATE(990000u, 1010000u);
    const bool favors_quoted = GENERATE(false, true);
    const std::string separators(count, ',');
    const auto sample = favors_quoted ? "\"" + separators : ",\"" + separators + "\",,";
    const SpeculativeScanner scanner(make_parse_flags(',', '"'), sample.size());
    const auto result = scanner.speculate(1, 3, sample);
    const bool tie = count > 1000000;
    REQUIRE(result.ambiguous);
    CHECK((result.quoted_start_odds > 1) == favors_quoted);
    CHECK(result.used_probability_model == !tie);
    CHECK(result.used_record_size_heuristic == tie);
    CHECK(result.assumed_start_state.quote_escape == (favors_quoted && !tie));
}
#endif

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("Parsed chunk rows split edge fragments from complete rows", "[raw_csv_parse][fragments]") {
    CSVParserCore<std::vector<CSVRow>> parser(
        internals::make_parse_flags(',', '"'),
        internals::WhitespaceMap()
    );

    SECTION("record-boundary chunk keeps trailing partial row as suffix") {
        std::vector<CSVRow> parsed_rows;
        auto chunk = std::make_shared<std::string>("id,value\n1,\"long");

        const auto parse_result = parser.parse_chunk(*chunk, chunk, parsed_rows);
        auto rows = split_parsed_chunk_rows(
            0,
            *chunk,
            chunk,
            parse_result,
            std::move(parsed_rows),
            true
        );

        REQUIRE(rows.prefix_fragment.empty());
        REQUIRE(rows.complete_rows.size() == 1);
        REQUIRE(rows.complete_rows[0][0] == "id");
        REQUIRE(rows.suffix_fragment.bytes == "1,\"long");
        REQUIRE(rows.suffix_fragment.ending_state.quote_escape);
    }

    SECTION("continuation chunk keeps leading partial row as prefix") {
        std::vector<CSVRow> parsed_rows;
        auto chunk = std::make_shared<std::string>(" value\",2\n3,Bob\n4,\"tail");
        ParserChunkOptions options(ParserDFAState(true));

        const auto parse_result = parser.parse_chunk(*chunk, chunk, parsed_rows, options);
        auto rows = split_parsed_chunk_rows(
            1,
            *chunk,
            chunk,
            parse_result,
            std::move(parsed_rows),
            false
        );

        REQUIRE(rows.prefix_fragment.bytes == " value\",2");
        REQUIRE(rows.complete_rows.size() == 1);
        REQUIRE(rows.complete_rows[0][0] == "3");
        REQUIRE(rows.complete_rows[0][1] == "Bob");
        REQUIRE(rows.suffix_fragment.bytes == "4,\"tail");
        REQUIRE(rows.suffix_fragment.ending_state.quote_escape);
    }

    SECTION("continuation prefix preserves embedded newlines") {
        std::vector<CSVRow> parsed_rows;
        auto chunk = std::make_shared<std::string>("line one\nline two\",tail\nnext,row\npartial");
        ParserChunkOptions options(ParserDFAState(true));

        const auto parse_result = parser.parse_chunk(*chunk, chunk, parsed_rows, options);
        auto rows = split_parsed_chunk_rows(
            2,
            *chunk,
            chunk,
            parse_result,
            std::move(parsed_rows),
            false
        );

        REQUIRE(rows.prefix_fragment.bytes == "line one\nline two\",tail");
        REQUIRE(rows.complete_rows.size() == 1);
        REQUIRE(rows.complete_rows[0][0] == "next");
        REQUIRE(rows.complete_rows[0][1] == "row");
        REQUIRE(rows.suffix_fragment.bytes == "partial");
    }

    SECTION("continuation chunk without a record boundary is one prefix fragment") {
        std::vector<CSVRow> parsed_rows;
        auto chunk = std::make_shared<std::string>(" still inside the same quoted field");
        ParserChunkOptions options(ParserDFAState(true));

        const auto parse_result = parser.parse_chunk(*chunk, chunk, parsed_rows, options);
        auto rows = split_parsed_chunk_rows(
            2,
            *chunk,
            chunk,
            parse_result,
            std::move(parsed_rows),
            false
        );

        REQUIRE(rows.prefix_fragment.bytes == *chunk);
        REQUIRE(rows.prefix_fragment.ending_state.quote_escape);
        REQUIRE(rows.complete_rows.empty());
        REQUIRE(rows.suffix_fragment.empty());
    }
}

#if CSV_ENABLE_THREADS
TEST_CASE("Speculative validator repairs wrongly seeded continuation chunks", "[raw_csv_parse][speculative][validator]") {
    ChunkParserCore chunk0_parser(
        internals::make_parse_flags(',', '"'),
        internals::WhitespaceMap()
    );
    ChunkParserCore chunk1_parser(
        internals::make_parse_flags(',', '"'),
        internals::WhitespaceMap()
    );
    ChunkParserCore repair_parser(
        internals::make_parse_flags(',', '"'),
        internals::WhitespaceMap()
    );

    auto chunk0 = std::make_shared<std::string>("id,text,status\n1,\"hello ");
    std::vector<CSVRow> parsed0;
    const auto result0 = chunk0_parser.parse_chunk(*chunk0, chunk0, parsed0);
    auto rows0 = split_parsed_chunk_rows(0, *chunk0, chunk0, result0, std::move(parsed0), true);

    auto chunk1 = std::make_shared<std::string>("world\",ok\n2,done,ok\n");
    std::vector<CSVRow> parsed1_wrong;
    const auto result1_wrong = chunk1_parser.parse_chunk(
        *chunk1,
        chunk1,
        parsed1_wrong,
        ParserChunkOptions(ParserDFAState(false))
    );
    auto rows1_wrong = split_parsed_chunk_rows(
        1,
        *chunk1,
        chunk1,
        result1_wrong,
        std::move(parsed1_wrong),
        false
    );

    std::vector<CSVRow> output;
    SpeculativeParseValidator<std::vector<CSVRow>> validator(repair_parser, output);

    validator.validate_and_release(std::move(rows0));
    REQUIRE(output.size() == 1);
    REQUIRE(output[0][0] == "id");

    validator.validate_and_release(std::move(rows1_wrong));
    validator.finish();

    REQUIRE(validator.repair_count() == 1);
    REQUIRE(output.size() == 3);
    REQUIRE(output[1][0] == "1");
    REQUIRE(output[1][1] == "hello world");
    REQUIRE(output[1][2] == "ok");
    REQUIRE(output[2][0] == "2");
    REQUIRE(output[2][1] == "done");
    REQUIRE(output[2][2] == "ok");
}

TEST_CASE("Speculative validator batch-releases repaired rows to RowCollection", "[raw_csv_parse][speculative][validator][row_deque]") {
    ChunkParserCore chunk0_parser(
        internals::make_parse_flags(',', '"'),
        internals::WhitespaceMap()
    );
    ChunkParserCore chunk1_parser(
        internals::make_parse_flags(',', '"'),
        internals::WhitespaceMap()
    );
    ChunkParserCore repair_parser(
        internals::make_parse_flags(',', '"'),
        internals::WhitespaceMap()
    );

    auto chunk0 = std::make_shared<std::string>("id,text,status\n1,\"hello ");
    std::vector<CSVRow> parsed0;
    const auto result0 = chunk0_parser.parse_chunk(*chunk0, chunk0, parsed0);
    auto rows0 = split_parsed_chunk_rows(0, *chunk0, chunk0, result0, std::move(parsed0), true);

    auto chunk1 = std::make_shared<std::string>("world\",ok\n2,done,ok\n");
    std::vector<CSVRow> parsed1_wrong;
    const auto result1_wrong = chunk1_parser.parse_chunk(
        *chunk1,
        chunk1,
        parsed1_wrong,
        ParserChunkOptions(ParserDFAState(false))
    );
    auto rows1_wrong = split_parsed_chunk_rows(
        1,
        *chunk1,
        chunk1,
        result1_wrong,
        std::move(parsed1_wrong),
        false
    );

    RowCollection output;
    SpeculativeParseValidator<RowCollection> validator(repair_parser, output);

    validator.validate_and_release(std::move(rows0));
    validator.validate_and_release(std::move(rows1_wrong));
    validator.finish();

    REQUIRE(validator.repair_count() == 1);
    std::vector<CSVRow> queued;
    output.drain_front(queued, output.size());
    REQUIRE(queued.size() == 3);
    REQUIRE(queued[0][0] == "id");
    REQUIRE(queued[1][0] == "1");
    REQUIRE(queued[1][1] == "hello world");
    REQUIRE(queued[2][0] == "2");
    REQUIRE(queued[2][1] == "done");
}

TEST_CASE("Speculative validator carries split rows across chunks without record boundaries", "[raw_csv_parse][speculative][validator]") {
    ChunkParserCore chunk0_parser(
        internals::make_parse_flags(',', '"'),
        internals::WhitespaceMap()
    );
    ChunkParserCore chunk1_parser(
        internals::make_parse_flags(',', '"'),
        internals::WhitespaceMap()
    );
    ChunkParserCore chunk2_parser(
        internals::make_parse_flags(',', '"'),
        internals::WhitespaceMap()
    );
    ChunkParserCore repair_parser(
        internals::make_parse_flags(',', '"'),
        internals::WhitespaceMap()
    );

    auto chunk0 = std::make_shared<std::string>("id,text,status\n1,\"alpha");
    std::vector<CSVRow> parsed0;
    const auto result0 = chunk0_parser.parse_chunk(*chunk0, chunk0, parsed0);
    auto rows0 = split_parsed_chunk_rows(0, *chunk0, chunk0, result0, std::move(parsed0), true);

    auto chunk1 = std::make_shared<std::string>(" beta");
    std::vector<CSVRow> parsed1;
    const auto result1 = chunk1_parser.parse_chunk(
        *chunk1,
        chunk1,
        parsed1,
        ParserChunkOptions(ParserDFAState(true))
    );
    auto rows1 = split_parsed_chunk_rows(1, *chunk1, chunk1, result1, std::move(parsed1), false);

    auto chunk2 = std::make_shared<std::string>(" gamma\",ok\n");
    std::vector<CSVRow> parsed2;
    const auto result2 = chunk2_parser.parse_chunk(
        *chunk2,
        chunk2,
        parsed2,
        ParserChunkOptions(ParserDFAState(true))
    );
    auto rows2 = split_parsed_chunk_rows(2, *chunk2, chunk2, result2, std::move(parsed2), false);

    std::vector<CSVRow> output;
    SpeculativeParseValidator<std::vector<CSVRow>> validator(repair_parser, output);

    validator.validate_and_release(std::move(rows0));
    REQUIRE(output.size() == 1);

    validator.validate_and_release(std::move(rows1));
    REQUIRE(output.size() == 1);

    validator.validate_and_release(std::move(rows2));
    validator.finish();

    REQUIRE(validator.repair_count() == 0);
    REQUIRE(output.size() == 2);
    REQUIRE(output[1][0] == "1");
    REQUIRE(output[1][1] == "alpha beta gamma");
    REQUIRE(output[1][2] == "ok");
}
#endif
#endif

#if CSV_ENABLE_THREADS
namespace {
    std::shared_ptr<parallel::IndexedTaskPool> worker_pool(size_t workers) {
        return std::make_shared<parallel::IndexedTaskPool>(workers);
    }

    template<class Queue, class Config = ColNamesPtr>
    struct PrefixSink {
        Queue rows;
        Config config{};
        std::mutex mutex;
        std::condition_variable ready;
        bool saw_prefix = false;
    };

    template<class Queue, class Config, class Payload>
    void csv_append_rows(PrefixSink<Queue, Config>& sink, Payload&& rows) {
        std::lock_guard<std::mutex> lock(sink.mutex);
        using csv::internals::csv_append_rows;
        csv_append_rows(sink.rows, std::move(rows));
        sink.ready.notify_one();
    }

    // The split leaves the second record's terminator in the delayed slice.
    constexpr size_t first_slice_size = sizeof("a,1\nb,2") - 1;

    template<class Parser, class Sink>
    struct PausingParser : Parser {
        PausingParser(const ParseFlagMap& flags, const WhitespaceMap& whitespace, Sink* sink)
            : Parser(flags, whitespace, sink->config), sink_(sink) {}

        template<class Payload>
        ParserChunkResult parse_chunk(csv::string_view text, std::shared_ptr<void> owner,
                                      Payload& rows, const ParserChunkOptions& options) {
            if (options.source_start == first_slice_size) {
                // Only publication lets this slice proceed. A regression to
                // waiting for the full window would otherwise deadlock here.
                std::unique_lock<std::mutex> lock(sink_->mutex);
                sink_->saw_prefix = sink_->ready.wait_for(lock, std::chrono::seconds(3),
                    [this] { return !sink_->rows.empty(); });
            }
            return Parser::parse_chunk(text, std::move(owner), rows, options);
        }

        Sink* sink_;
    };

    template<class Parser, class Payload, class Sink>
    void check_prefix_release(Sink& sink, const char* input) {
        const auto flags = make_parse_flags(',', '"');
        auto bytes = std::make_shared<std::string>(input);
        const auto chunks = make_speculative_parse_chunks(*bytes, bytes, first_slice_size, SpeculativeScanner(flags));
        ParallelChunkParser<PausingParser<Parser, Sink>, Payload, Sink*> parser(
            flags, WhitespaceMap(), worker_pool(2), &sink);
        const auto result = parser.parse_chunks(chunks, sink);
        REQUIRE(result.chunks_processed == 2);
        REQUIRE(sink.saw_prefix);
    }
}

TEST_CASE("Parallel parser releases the validated prefix before a later slice finishes",
          "[speculative][parallel][ordered]") {
    SECTION("Packed rows") {
        PrefixSink<std::vector<CSVRow>> sink;
        check_prefix_release<ChunkParserCore, std::vector<CSVRow>>(sink, "a,1\nb,2\nc,3\n");
        REQUIRE(sink.rows.size() == 3);
        CSVError error;
        CHECK(sink.rows[0].try_field(0, error) == "a");
        CHECK(sink.rows[1].try_field(1, error) == "2");
        CHECK(sink.rows[2].try_field(0, error) == "c");
    }

    SECTION("Compact callback batches") {
        PrefixSink<CallbackQueue> sink;
        check_prefix_release<CSVScanner<CallbackOutput>, CallbackBatch>(sink, "a,1\nb,2\nc,3\n");
        std::vector<std::string> records;
        while (!sink.rows.empty()) {
            const auto batch = sink.rows.take();
            for (size_t i = batch.first; i < batch.rows.size(); ++i) {
                const auto& row = batch.rows[i];
                records.emplace_back(batch.input.data() + row.start, row.length);
            }
        }
        CHECK(records == std::vector<std::string>{"a,1", "b,2", "c,3"});
    }
}

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("ParallelCSVParser repairs speculative worker output in order", "[raw_csv_parse][speculative][parallel]") {
    const auto parse_flags = internals::make_parse_flags(',', '"');
    const auto ws_flags = internals::WhitespaceMap();

    auto chunk0 = std::make_shared<std::string>("id,text,status\n1,\"hello ");
    SpeculativeParseChunk first;
    first.sequence_number = 0;
    first.offset = 0;
    first.bytes = *chunk0;
    first.owner = chunk0;
    first.speculation.sequence_number = 0;
    first.speculation.assumed_start_state = ParserDFAState(false);
    first.starts_at_record_boundary = true;

    auto chunk1 = std::make_shared<std::string>("world\",ok\n2,done,ok\n");
    SpeculativeParseChunk second;
    second.sequence_number = 1;
    second.offset = chunk0->size();
    second.bytes = *chunk1;
    second.owner = chunk1;
    second.speculation.sequence_number = 1;
    second.speculation.assumed_start_state = ParserDFAState(false);
    second.starts_at_record_boundary = false;

    std::vector<SpeculativeParseChunk> chunks;
    chunks.push_back(first);
    chunks.push_back(second);

    std::vector<CSVRow> output;
    ParallelCSVParser<> parser(parse_flags, ws_flags, worker_pool(2), nullptr);
    const auto result = parser.parse_chunks(chunks, output);

    REQUIRE(result.chunks_processed == 2);
    REQUIRE(result.repair_count == 1);
    REQUIRE(output.size() == 3);
    REQUIRE(output[0][0] == "id");
    REQUIRE(output[1][0] == "1");
    REQUIRE(output[1][1] == "hello world");
    REQUIRE(output[1][2] == "ok");
    REQUIRE(output[2][0] == "2");
    REQUIRE(output[2][1] == "done");
    REQUIRE(output[2][2] == "ok");
}

TEST_CASE("ParallelCSVParser parses caller-owned chunks from the speculative scanner", "[raw_csv_parse][speculative][parallel]") {
    const auto parse_flags = internals::make_parse_flags(',', '"');
    const auto ws_flags = internals::WhitespaceMap();
    SpeculativeScanner scanner(parse_flags, 8);

    auto input = std::make_shared<std::string>(
        "id,text,status\n"
        "1,\"alpha\nbeta\",ok\n"
        "2,plain,ok\n"
        "3,\"comma,value\",ok\n"
    );

    auto chunks = make_speculative_parse_chunks(*input, input, 9, scanner);
    REQUIRE(chunks.size() > 3);

    std::vector<CSVRow> output;
    ParallelCSVParser<> parser(parse_flags, ws_flags, worker_pool(3), nullptr);
    const auto result = parser.parse_chunks(chunks, output);

    REQUIRE(result.chunks_processed == chunks.size());
    REQUIRE(output.size() == 4);
    REQUIRE(output[0][0] == "id");
    REQUIRE(output[1][0] == "1");
    REQUIRE(output[1][1] == "alpha\nbeta");
    REQUIRE(output[1][2] == "ok");
    REQUIRE(output[2][0] == "2");
    REQUIRE(output[2][1] == "plain");
    REQUIRE(output[2][2] == "ok");
    REQUIRE(output[3][0] == "3");
    REQUIRE(output[3][1] == "comma,value");
    REQUIRE(output[3][2] == "ok");
}

TEST_CASE("ParallelCSVParser preserves column names for emitted rows", "[raw_csv_parse][speculative][parallel]") {
    const auto parse_flags = internals::make_parse_flags(',', '"');
    const auto ws_flags = internals::WhitespaceMap();
    auto col_names = std::make_shared<internals::ColNames>();
    col_names->set_col_names({ "id", "name", "status" });

    SpeculativeScanner scanner(parse_flags, 8);
    auto input = std::make_shared<std::string>(
        "1,Alice,ready\n"
        "2,Bob,done\n"
    );

    auto chunks = make_speculative_parse_chunks(*input, input, 8, scanner);
    REQUIRE(chunks.size() > 1);

    std::vector<CSVRow> output;
    ParallelCSVParser<> parser(parse_flags, ws_flags, worker_pool(2), col_names);
    const auto result = parser.parse_chunks(chunks, output);

    REQUIRE(result.chunks_processed == chunks.size());
    REQUIRE(output.size() == 2);
    REQUIRE(output[0]["id"].get<int>() == 1);
    REQUIRE(output[0]["name"].get<std::string>() == "Alice");
    REQUIRE(output[0]["status"].get<std::string>() == "ready");
    REQUIRE(output[1]["id"].get<int>() == 2);
    REQUIRE(output[1]["name"].get<std::string>() == "Bob");
    REQUIRE(output[1]["status"].get<std::string>() == "done");
}

TEST_CASE("ParallelCSVParser can leave the final split row pending", "[raw_csv_parse][speculative][parallel]") {
    const auto parse_flags = internals::make_parse_flags(',', '"');
    const auto ws_flags = internals::WhitespaceMap();

    auto chunk0 = std::make_shared<std::string>("id,text,status\n1,\"alpha");
    SpeculativeParseChunk first;
    first.sequence_number = 0;
    first.offset = 0;
    first.bytes = *chunk0;
    first.owner = chunk0;
    first.speculation.sequence_number = 0;
    first.speculation.assumed_start_state = ParserDFAState(false);
    first.starts_at_record_boundary = true;

    auto chunk1 = std::make_shared<std::string>(" beta");
    SpeculativeParseChunk second;
    second.sequence_number = 1;
    second.offset = chunk0->size();
    second.bytes = *chunk1;
    second.owner = chunk1;
    second.speculation.sequence_number = 1;
    second.speculation.assumed_start_state = ParserDFAState(true);
    second.starts_at_record_boundary = false;

    std::vector<SpeculativeParseChunk> chunks;
    chunks.push_back(first);
    chunks.push_back(second);

    std::vector<CSVRow> output;
    ParallelCSVParser<> parser(parse_flags, ws_flags, worker_pool(2), nullptr);
    const auto result = parser.parse_chunks(chunks, output, false);

    REQUIRE(result.chunks_processed == 2);
    REQUIRE(result.repair_count == 0);
    REQUIRE(result.has_pending_suffix);
    REQUIRE(result.complete_prefix_length == std::string("id,text,status\n").size());
    REQUIRE(result.ending_state.quote_escape);
    REQUIRE(output.size() == 1);
    REQUIRE(output[0][0] == "id");
}

TEST_CASE("ParallelCSVParser repairs chunks split between CR and LF", "[raw_csv_parse][speculative][parallel]") {
    const auto parse_flags = internals::make_parse_flags(',', '"');
    const auto ws_flags = internals::WhitespaceMap();
    SpeculativeScanner scanner(parse_flags, 4);

    auto input = std::make_shared<std::string>("A,B\r\nC,D\r\n");
    auto chunks = make_speculative_parse_chunks(*input, input, 4, scanner);
    REQUIRE(chunks.size() == 3);

    std::vector<CSVRow> output;
    ParallelCSVParser<> parser(parse_flags, ws_flags, worker_pool(2), nullptr);
    const auto result = parser.parse_chunks(chunks, output);

    REQUIRE(result.chunks_processed == chunks.size());
    REQUIRE(result.repair_count >= 1);
    REQUIRE(output.size() == 2);
    REQUIRE(output[0][0] == "A");
    REQUIRE(output[0][1] == "B");
    REQUIRE(output[1][0] == "C");
    REQUIRE(output[1][1] == "D");
}

#if !defined(__EMSCRIPTEN__)
TEST_CASE("Speculative file parsing preserves row order and split quoted rows", "[raw_csv_parse][speculative][mmap]") {
    FileGuard cleanup("./tests/data/tmp_speculative_mmap.csv");

    const size_t window_size = internals::CSV_CHUNK_SIZE_FLOOR;
    const std::string padding(window_size - 128, 'x');
    std::string content;
    size_t generated_rows = 0;
    while (content.size() < internals::CSV_HEAD_PREVIEW_SIZE + window_size / 2 - 48) {
        content += std::to_string(generated_rows);
        content += ",prefix,row\n";
        generated_rows++;
    }

    content += "tail-quoted,\"alpha\n";
    content += padding;
    content += "\nomega\",ok\n";
    content += "tail-plain,done,ok";

    {
        std::ofstream out(cleanup.filename, std::ios::binary);
        out << content;
    }

    CSVFormat format;
    format.no_header()
        .delimiter(',')
        .chunk_size(window_size)
        .speculative_parallel_min_bytes(1)
        .speculative_parallel_threads(2);

    RowCollection output;
    ReadDriver parser(std::unique_ptr<internals::Source>(new internals::MmapSource(cleanup.filename)), format);
    parser.set_output(output);

    while (!parser.eof()) {
        parser.next(window_size);
    }

    std::vector<CSVRow> rows;
    output.drain_front(rows, output.size());
    REQUIRE(rows.size() == generated_rows + 2);
    REQUIRE(rows[0][0] == "0");
    REQUIRE(rows[generated_rows - 1][0].get<std::string>() == std::to_string(generated_rows - 1));
    REQUIRE(rows[generated_rows][0] == "tail-quoted");
    REQUIRE(rows[generated_rows][1].get<std::string>() == "alpha\n" + padding + "\nomega");
    REQUIRE(rows[generated_rows][2] == "ok");
    REQUIRE(rows[generated_rows + 1][0] == "tail-plain");
    REQUIRE(rows[generated_rows + 1][1] == "done");
    REQUIRE(rows[generated_rows + 1][2] == "ok");
}
#endif

TEST_CASE("Speculative stream parsing preserves row order and split worker chunks", "[raw_csv_parse][speculative][stream]") {
    const size_t window_size = internals::CSV_CHUNK_SIZE_FLOOR;
    std::string content;
    size_t generated_rows = 0;
    while (content.size() < window_size / 2 - 48) {
        content += std::to_string(generated_rows);
        content += ",prefix,row\n";
        generated_rows++;
    }

    content += "tail-quoted,\"alpha\n";
    content.append(window_size / 2, 'x');
    content += "\nomega\",ok\n";
    content += "tail-plain,done,ok\n";

    std::stringstream input(content);
    CSVFormat format;
    format.no_header()
        .delimiter(',')
        .chunk_size(window_size)
        .speculative_parallel_min_bytes(1)
        .speculative_parallel_threads(2);

    RowCollection output;
    ReadDriver parser(std::unique_ptr<internals::Source>(new internals::StreamSource<std::stringstream>(input)), format);
    parser.set_output(output);

    while (!parser.eof()) {
        parser.next(window_size);
    }

    REQUIRE(parser.parse_worker_count() == 2);
    REQUIRE(parser.speculative_diagnostics().chunks > 0);
    std::vector<CSVRow> rows;
    output.drain_front(rows, output.size());
    REQUIRE(rows.size() == generated_rows + 2);
    REQUIRE(rows[0][0] == "0");
    REQUIRE(rows[generated_rows - 1][0].get<std::string>() == std::to_string(generated_rows - 1));
    REQUIRE(rows[generated_rows][0] == "tail-quoted");
    REQUIRE(rows[generated_rows][1].get<std::string>() == "alpha\n" + std::string(window_size / 2, 'x') + "\nomega");
    REQUIRE(rows[generated_rows][2] == "ok");
    REQUIRE(rows[generated_rows + 1][0] == "tail-plain");
    REQUIRE(rows[generated_rows + 1][1] == "done");
    REQUIRE(rows[generated_rows + 1][2] == "ok");
}

TEST_CASE("Speculative stream parsing carries quoted rows across buffered windows", "[raw_csv_parse][speculative][stream]") {
    const size_t window_size = internals::CSV_CHUNK_SIZE_FLOOR;
    const std::string padding(window_size - 64, 'q');
    std::string content = "first," + std::string(128, 'a') + ",row\n";
    content += "big,\"";
    content += padding;
    content += "\",ok\n";
    content += "last,ok,row\n";

    std::stringstream input(content);
    CSVFormat format;
    format.no_header()
        .delimiter(',')
        .chunk_size(window_size)
        .speculative_parallel_min_bytes(1)
        .speculative_parallel_threads(2);

    RowCollection output;
    ReadDriver parser(std::unique_ptr<internals::Source>(new internals::StreamSource<std::stringstream>(input)), format);
    parser.set_output(output);

    while (!parser.eof()) {
        parser.next(window_size);
    }

    REQUIRE(parser.speculative_diagnostics().chunks > 0);
    std::vector<CSVRow> rows;
    output.drain_front(rows, output.size());
    REQUIRE(rows.size() == 3);
    REQUIRE(rows[0][0] == "first");
    REQUIRE(rows[1][0] == "big");
    REQUIRE(rows[1][1].get<std::string>() == padding);
    REQUIRE(rows[1][2] == "ok");
    REQUIRE(rows[2][0] == "last");
}

TEST_CASE("Speculative stream parsing flushes pending suffix once at EOF", "[raw_csv_parse][speculative][stream]") {
    const size_t window_size = internals::CSV_CHUNK_SIZE_FLOOR;
    const size_t request_size = GENERATE(size_t{32}, internals::CSV_CHUNK_SIZE_FLOOR);
    const std::string padding(window_size - std::string("final,\"\",done").size(), 'z');
    std::string content = "first,ok,row\n";
    content += "final,\"";
    content += padding;
    content += "\",done";

    std::stringstream input(content);
    CSVFormat format;
    format.no_header()
        .delimiter(',')
        .chunk_size(window_size)
        .speculative_parallel_min_bytes(1)
        .speculative_parallel_threads(2);

    RowCollection output;
    ReadDriver parser(std::unique_ptr<internals::Source>(new internals::StreamSource<std::stringstream>(input)), format);
    parser.set_output(output);

    // The caller can keep requesting a small read even when the remaining
    // record needs the full configured budget.
    for (size_t i = 0; i < 3 && !parser.eof(); ++i) {
        parser.next(request_size);
        REQUIRE_FALSE(parser.error());
        // The retained preview can exceed a 32-byte request. It still splits
        // into at most two worker slices per window.
        if (i == 0) REQUIRE(parser.speculative_diagnostics().chunks <= 2);
    }
    REQUIRE(parser.eof());

    REQUIRE(parser.speculative_diagnostics().chunks > 0);
    std::vector<CSVRow> rows;
    output.drain_front(rows, output.size());
    REQUIRE(rows.size() == 2);
    REQUIRE(rows[0][0] == "first");
    REQUIRE(rows[1][0] == "final");
    REQUIRE(rows[1][1].get<std::string>() == padding);
    REQUIRE(rows[1][2] == "done");
}
#endif

namespace {
    struct TypedTestRecord {
        std::shared_ptr<void>* backing() noexcept { return &owner; }
        std::shared_ptr<void> owner;
        csv::string_view borrowed;
        std::string text;
        int number = -1;
        CSVConversionError number_error = CSVConversionError::None;
        size_t width = 0;
        size_t source_offset = 0;
        size_t raw_length = 0;
    };

    struct TypedTestPlan {
        std::vector<size_t> columns;

        std::array<BoundRowSink::Read, 3> readers;
        static constexpr bool dense = false;
        static size_t read_record(csv::string_view, const simd::SentinelVecs&, const ParseFlagMap&,
            const std::shared_ptr<void>&, TypedTestRecord&) { return 0; }

        void begin(TypedTestRecord& row) const { row = TypedTestRecord(); }

        void field(TypedTestRecord& row, size_t slot, csv::string_view text) const {
            if (slot == 0) {
                row.text.assign(text.data(), text.size());
                row.borrowed = text;
            }
            if (slot == 1) row.number_error = convert_field_span(text, row.number);
        }
    };

    using TypedTestParallelParser = ParallelChunkParser<
        BoundChunkParser<TypedTestPlan, TypedTestRecord>, std::vector<TypedTestRecord>, const TypedTestPlan*>;
}

TEST_CASE("Bound records keep conversion errors in order when a later slice pauses",
          "[speculative][parallel][ordered][bound_reads]") {
    const bool first_bad = GENERATE(false, true);
    const TypedTestPlan plan{{0, 1}, {}};
    PrefixSink<std::vector<TypedTestRecord>, const TypedTestPlan*> sink;
    sink.config = &plan;
    check_prefix_release<BoundChunkParser<TypedTestPlan, TypedTestRecord>, std::vector<TypedTestRecord>>(
        sink, first_bad ? "a,x\nb,2\nc,3\n" : "a,1\nb,2\nc,x\n");
    REQUIRE(sink.rows.size() == 3);
    // The helper has released its own reference to the input.
    for (const auto& row : sink.rows) {
        REQUIRE(row.owner);
        CHECK(row.borrowed == csv::string_view(row.text));
    }
    CHECK(sink.rows[0].text == "a");
    CHECK(sink.rows[1].text == "b");
    CHECK(sink.rows[2].text == "c");
    CHECK(sink.rows[1].number == 2);
    CHECK(sink.rows[first_bad ? 0 : 2].number_error == CSVConversionError::NotANumber);
    CHECK(sink.rows[first_bad ? 0 : 2].number == -1);
    CHECK(sink.rows[first_bad ? 2 : 0].number == (first_bad ? 3 : 1));
}

TEST_CASE("Typed speculative repair preserves serial values and record boundaries", "[raw_csv_parse][speculative]") {
    auto bytes = std::make_shared<std::string>(
        "\"skip\"\"me\",\"first\nsecond\"\"!\", 10 \r\n"
        "next,last,20\r\n"
        "short\n"
        "final,last,30"
    );
    const auto flags = make_parse_flags(',', '"');
    const auto ws = make_ws_flags(std::vector<char>{' '});
    const TypedTestPlan plan{{1, 2, (std::numeric_limits<size_t>::max)()}, {}};
    constexpr size_t source_start = 73;
    auto chunks = make_speculative_parse_chunks(*bytes, bytes, 17, SpeculativeScanner(flags), source_start);
    // The second chunk starts inside the selected multiline field.
    chunks[1].speculation.assumed_start_state = ParserDFAState();

    TypedTestParallelParser parallel(flags, ws, worker_pool(2), &plan);
    ThreadSafeDeque<TypedTestRecord> released;
    const auto result = parallel.parse_chunks(chunks, released);
    REQUIRE(result.repair_count > 0);
    REQUIRE(result.complete_prefix_length == bytes->size());

    BoundChunkParser<TypedTestPlan, TypedTestRecord> serial(flags, ws, &plan);
    std::vector<TypedTestRecord> serial_rows;
    serial.parse_chunk(*bytes, bytes, serial_rows, ParserChunkOptions({}, source_start));
    serial.end_feed();
    REQUIRE(serial_rows.size() == 4);
    REQUIRE(serial_rows[0].text == "first\nsecond\"!");
    REQUIRE(serial_rows[0].number == 10);
    REQUIRE(serial_rows[2].width == 1);
    REQUIRE(serial_rows[2].text.empty());
    REQUIRE(serial_rows[3].number == 30);

    REQUIRE(released.size() == serial_rows.size());
    CSVParserCore<std::vector<CSVRow>> replay(flags, ws);
    for (const auto& expected : serial_rows) {
        const auto row = released.pop_front();
        REQUIRE(row.width == expected.width);
        REQUIRE(row.source_offset == expected.source_offset);
        REQUIRE(row.raw_length == expected.raw_length);
        REQUIRE(row.text == expected.text);
        REQUIRE(row.borrowed == csv::string_view(expected.text));
        REQUIRE(row.number == expected.number);
        std::vector<CSVRow> rows;
        const auto remaining = csv::string_view(*bytes).substr(row.source_offset - source_start);
        replay.parse_prefix(remaining, bytes, rows, ParserChunkOptions({}, row.source_offset), 1, true);
        REQUIRE(rows.size() == 1);
        REQUIRE(rows[0].size() == row.width);
        REQUIRE(rows[0].byte_offset() == row.source_offset);
        if (row.width > 1) {
            CSVError error;
            REQUIRE(rows[0].try_field(1, error) == csv::string_view(row.text));
            REQUIRE_FALSE(error);
        }
    }
    REQUIRE(released.empty());
}

TEST_CASE("Speculative fragment repair retains a blank record at a window boundary",
    "[raw_csv_parse][speculative]") {
    auto bytes = std::make_shared<std::string>("a\n\nb");
    const auto flags = make_parse_flags(',', '"');
    const auto chunks = make_speculative_parse_chunks(*bytes, bytes, 2, SpeculativeScanner(flags));

    SECTION("Ordinary rows") {
        ParallelCSVParser<> parallel(flags, WhitespaceMap{}, worker_pool(2), nullptr);
        std::vector<CSVRow> rows;
        parallel.parse_chunks(chunks, rows);
        REQUIRE(rows.size() == 3);
        REQUIRE(rows[1].size() == 0);
        REQUIRE(rows[1].byte_offset() == 2);
        REQUIRE(rows[2].raw_length() == sizeof("b") - 1);
    }

    SECTION("Typed records") {
        const TypedTestPlan plan{{0}, {}};
        TypedTestParallelParser parallel(flags, WhitespaceMap{}, worker_pool(2), &plan);
        ThreadSafeDeque<TypedTestRecord> rows;
        parallel.parse_chunks(chunks, rows);
        REQUIRE(rows.size() == 3);
        REQUIRE(rows.pop_front().text == "a");
        const auto blank = rows.pop_front();
        REQUIRE(blank.width == 0);
        REQUIRE(blank.source_offset == 2);
        REQUIRE(blank.raw_length == 0);
        REQUIRE(rows.pop_front().text == "b");
    }
}

#endif

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("Stream parsing stays serial when runtime threading is disabled", "[raw_csv_parse][stream]") {
    std::stringstream input(
        "a,b,c\n"
        "1,2,3\n"
        "4,5,6\n"
    );
    CSVFormat format;
    format.no_header()
        .delimiter(',')
        .threading(false);

    RowCollection output;
    ReadDriver parser(std::unique_ptr<internals::Source>(new internals::StreamSource<std::stringstream>(input)), format);
    parser.set_output(output);
    parser.next(internals::CSV_CHUNK_SIZE_FLOOR);

    REQUIRE(parser.parse_worker_count() == 1);
    REQUIRE(parser.speculative_diagnostics().chunks == 0);
    std::vector<CSVRow> rows;
    output.drain_front(rows, output.size());
    REQUIRE(rows.size() == 3);
    REQUIRE(rows[0][0] == "a");
    REQUIRE(rows[2][2] == "6");
}

TEST_CASE("Runtime threading switch keeps stream parsing synchronous", "[raw_csv_parse][stream]") {
    std::stringstream input(
        "a,b,c\n"
        "1,2,3\n"
        "4,5,6\n"
    );
    CSVFormat format;
    format.no_header()
        .delimiter(',')
        .threading(false)
        .speculative_parallel_min_bytes(1)
        .speculative_parallel_threads(2);

    RowCollection output;
    ReadDriver parser(std::unique_ptr<internals::Source>(new internals::StreamSource<std::stringstream>(input)), format);
    parser.set_output(output);
    parser.next(internals::CSV_CHUNK_SIZE_FLOOR);

    REQUIRE(parser.parse_worker_count() == 1);
    REQUIRE(parser.speculative_diagnostics().chunks == 0);
    std::vector<CSVRow> rows;
    output.drain_front(rows, output.size());
    REQUIRE(rows.size() == 3);
    REQUIRE(rows[0][0] == "a");
    REQUIRE(rows[2][2] == "6");
}

#if !CSV_ENABLE_THREADS
TEST_CASE("Stream parsing stays serial in no-thread builds", "[raw_csv_parse][stream]") {
    std::stringstream input(
        "a,b,c\n"
        "1,2,3\n"
        "4,5,6\n"
    );
    CSVFormat format;
    format.no_header()
        .delimiter(',')
        .speculative_parallel_min_bytes(1)
        .speculative_parallel_threads(2);

    RowCollection output;
    ReadDriver parser(std::unique_ptr<internals::Source>(new internals::StreamSource<std::stringstream>(input)), format);
    parser.set_output(output);
    parser.next(internals::CSV_CHUNK_SIZE_FLOOR);

    REQUIRE(parser.parse_worker_count() == 1);
    REQUIRE(parser.speculative_diagnostics().chunks == 0);
    REQUIRE(output.size() == 3);
}
#endif
#endif
