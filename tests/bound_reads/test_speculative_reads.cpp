#include "fixtures.hpp"
#include "../shared/reader_checks.hpp"

#include <array>

#if CSV_ENABLE_THREADS
using namespace csv;
using namespace csv_test::bound_reads;

namespace {
    struct TypedIdentity {
        csv::string_view id;
        int quantity;
    };
}

template<>
struct csv::record_traits<TypedIdentity> {
    template<class Bind>
    static void columns(Bind bind) {
        bind(csv::column("id", &TypedIdentity::id), csv::column("quantity", &TypedIdentity::quantity));
    }
};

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

TEST_CASE("Ordered bindings resume after speculative repair and across source windows",
    "[bound_reads][ordered][speculative]") {
    // A borrowed field can span a worker boundary. Check offsets on both
    // sides and preserve the last good view when the final conversion fails.
    const bool threaded = GENERATE(false, true);
    CSVFormat format;
    format.header_row(0).threading(threaded).speculative_parallel_threads(2).speculative_parallel_min_bytes(1);
    CSVError setup;
    REQUIRE(format.try_chunk_size(bound_chunk_size, setup));
    for_bound_sources(repair_fixture_content(), format, [&](CSVReader& reader, CSVError& error) {
        int id = -1;
        csv::string_view note;
        unsigned quantity = 0;
        double price = 0;
        auto binding = reader.try_bind_columns(error, id, note, quantity, price);
        REQUIRE_FALSE(error);
        int next = 0;
        while (reader.try_read_row(binding, error)) {
            if (id != next || quantity != static_cast<unsigned>(next + 1000000) || price != next + 2000000)
                FAIL("Ordered binding lost its place in the input");
            if (id == spanning_row) CHECK(note.substr(0, 13) == "say \"hello\",\n");
            ++next;
        }
        CHECK(next == bound_row_count);
        CHECK(error.code == CSVErrorCode::ConversionFailed);
        CHECK(note == "normal padding across the input window");
        CHECK(id == bound_row_count - 1);
        if (threaded) csv_test::check_reader_path(reader, 2, csv_test::ParsePath::Speculative);
        else csv_test::check_reader_path(reader, 1, csv_test::ParsePath::Local);
    });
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
        CSVReader& alias = initial;
        initial = std::move(alias);
        CHECK(initial.n_rows() == static_cast<size_t>(spanning_row));
        CSVReader moved(std::move(initial));
        csv_test::check_reader_path(initial, 1, csv_test::ParsePath::Local);
        CHECK(moved.parse_worker_count() == 4);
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
