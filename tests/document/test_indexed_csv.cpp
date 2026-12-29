#include "fixtures.hpp"

#include <cstdio>
#include <limits>
#include <utility>

using namespace csv_test::document;

TEST_CASE("Indexed CSVRows retain names, ragged widths, and storage across edits and cache eviction") {
    FileGuard input("tests/data/indexed-row-handles.csv");
    write_fixture(input, "Name,Note\r\nfirst,\"two\r\nlines\"\r\nshort\r\nlast,plain,extra\r\n");
    csv::CSVFormat format;
    csv::CSVError error;
    format.header_row(0).column_names_policy(csv::ColumnNamePolicy::CASE_INSENSITIVE);
    REQUIRE(format.try_delimiter(',', error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_advance(1, error) == 1);
    REQUIRE_FALSE(error);
    const auto initial = file->try_read_rows(0, 1, error);
    REQUIRE_FALSE(error);
    REQUIRE(initial.size() == 1);
    const auto first = initial.front();
    CHECK(first.raw_length() == sizeof("first,\"two\r\nlines\"") - 1);
    CHECK(first.byte_offset() == 11);
    CHECK(first.try_field("note", error).get_sv() == "two\r\nlines");
    REQUIRE_FALSE(error);

    REQUIRE(file->try_advance(3, error) == 2);
    REQUIRE_FALSE(error);
    const auto last = file->try_read_row(2, error);
    REQUIRE_FALSE(error);
    CHECK(last.size() == 3);
    CHECK(last.try_field("NAME", error).get_sv() == "last");
    REQUIRE_FALSE(error);

    // Revert just one override to its decoded multiline value.
    REQUIRE(file->try_set_cell(0, 1, "updated", error));
    REQUIRE(file->try_set_cell(0, 0, "renamed", error));
    CHECK(file->try_changed_columns(0, error) == std::vector<size_t>{0, 1});
    REQUIRE(file->try_set_cell(0, 1, "two\r\nlines", error));
    CHECK(file->try_changed_columns(0, error) == std::vector<size_t>{0});
    CHECK(static_cast<Fields>(file->try_read_row(0, error)) == Fields{"renamed", "two\r\nlines"});
    REQUIRE_FALSE(error);

    REQUIRE(file->try_set_cell(1, 2, "surplus", error));
    CHECK(file->try_field_count(1, error) == 3);
    CHECK(file->try_read_cell(1, 1, error).empty());
    CHECK(file->try_read_cell(1, 2, error) == "surplus");
    const auto edited = file->try_read_row(1, error);
    REQUIRE_FALSE(error);
    const auto original = file->try_read_original_row(1, error);
    REQUIRE_FALSE(error);
    CHECK(edited.size() == 3);
    CHECK(original.size() == 1);
    CHECK(original.raw_length() == sizeof("short") - 1);
    CHECK(edited.raw_length() == 0);
    CHECK(edited.byte_offset() == original.byte_offset());

    REQUIRE(file->try_set_cell(1, 2, "newer", error));
    REQUIRE(file->try_insert_row(0, {"inserted", "typed"}, error));
    const auto inserted = file->try_read_row(0, error);
    REQUIRE_FALSE(error);
    CHECK(file->try_read_original_row(0, error).empty());
    const auto original_page = file->try_read_original_rows(0, 4, error);
    REQUIRE_FALSE(error);
    REQUIRE(original_page.size() == 4);
    CHECK(original_page[0].empty());
    CHECK(original_page[0].get_col_names() == std::vector<std::string>{"Name", "Note"});
    CHECK(original_page[2].raw_length() == sizeof("short") - 1);
    CHECK(inserted.raw_length() == 0);
    CHECK(inserted.byte_offset() == 0);
    file.reset();

    CHECK(first.try_field("NOTE", error).get_sv() == "two\r\nlines");
    CHECK(last.try_field("nAmE", error).get_sv() == "last");
    CHECK(edited.try_field(2, error).get_sv() == "surplus");
    CHECK(edited.try_field("name", error).get_sv() == "short");
    CHECK(inserted.try_field("note", error).get_sv() == "typed");
    REQUIRE_FALSE(error);
}

TEST_CASE("Relocating a partial index preserves edits, order, and paging across source windows") {
    FileGuard input("tests/data/indexed-large.csv");
    FileGuard relocated("tests/data/indexed-large-relocated.csv");
    FileGuard saved("tests/data/indexed-large-saved.csv");
    const size_t count = 500001;
    {
        std::ofstream out(input.filename, std::ios::binary);
        out << "id,note,value\n";
        for (size_t i = 0; i < count; ++i)
            out << i << ",record-number-" << i << ',' << i + 101 << '\n';
        out.close();
        REQUIRE(out.good());
    }
    csv::CSVError error;
    csv::CSVFormat format;
    format.header_row(0).threading(false).speculative_parallel_threads(1);
    REQUIRE(format.try_delimiter(',', error));
    REQUIRE(format.try_chunk_size(10000000, error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_advance(64, error) == 64);
    REQUIRE_FALSE(error);
    REQUIRE_FALSE(file->complete());

    REQUIRE(file->try_set_cell(36, 2, "early value edit", error));
    REQUIRE(file->try_set_cell(36, 1, "early note edit", error));
    CHECK(file->try_changed_columns(36, error) == std::vector<size_t>{1, 2});
    REQUIRE(file->try_set_cell(36, 2, "137", error));
    CHECK(file->try_changed_columns(36, error) == std::vector<size_t>{1});
    REQUIRE(file->try_swap_rows(0, 36, error));
    REQUIRE(file->try_insert_row(64, {"inserted", "pending", "600000"}, error));
    REQUIRE(file->try_set_cell(64, 1, "edited insertion", error));

    // Force future scans and random reads to use the relocated pathname.
    REQUIRE(std::rename(input.filename.c_str(), relocated.filename.c_str()) == 0);
    REQUIRE_FALSE(std::ifstream(input.filename, std::ios::binary).is_open());
    SECTION("Losing the source during indexing preserves the completed prefix") {
        const auto before = file->row_count();
        const auto added = file->try_advance(count, error);
        REQUIRE(error.code == csv::CSVErrorCode::ReadFailed);
        CHECK(file->row_count() == before + added);
        CHECK(file->row_count() < count);
        file->rebind_source(relocated.filename);
        CHECK_FALSE(file->try_write(saved.filename, error));
        CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    }
    SECTION("Rebind before reading the next source window") {
        file->rebind_source(relocated.filename);
        CHECK(file->row_count() == 65);
        const auto rebased = file->try_write_and_open(saved.filename, error);
        REQUIRE(rebased);
        REQUIRE_FALSE(error);
        REQUIRE(file->complete());
        REQUIRE(file->row_count() == count + 1);
        CHECK(rebased->complete());
        CHECK(rebased->row_count() == count + 1);
        CHECK(file->try_read_rows(count + 1, 2, error).empty());
        CHECK_FALSE(error);
        CHECK(file->try_read_rows(count + 2, 2, error).empty());
        CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
        CHECK(file->try_changed_columns(0, error) == std::vector<size_t>{1});
        CHECK(file->try_read_cell(0, 1, error) == "early note edit");
        CHECK(file->try_read_cell(36, 0, error) == "0");
        CHECK(file->try_is_inserted(64, error));
        CHECK(values(file->try_read_rows(63, 3, error)) == Values{
            {"63", "record-number-63", "164"},
            {"inserted", "edited insertion", "600000"},
            {"64", "record-number-64", "165"}});
        REQUIRE_FALSE(error);

        CHECK(values(rebased->try_read_rows(64, 2, error)) == Values{
            {"inserted", "edited insertion", "600000"},
            {"64", "record-number-64", "165"}});
        REQUIRE_FALSE(error);
        CHECK(values(rebased->try_read_rows(count, 2, error)) == Values{
            {"500000", "record-number-500000", "500101"}});
        CHECK_FALSE(error);
    }
}

TEST_CASE("An indexed editor distinguishes missing input from an unsupported encoding") {
    FileGuard input("tests/data/indexed-open-errors.csv");
    csv::CSVError error;
    CHECK_FALSE(csv::IndexedCSV::try_open(input.filename, error));
    CHECK(error.code == csv::CSVErrorCode::OpenFailed);
#if CSV_EXCEPTIONS_ENABLED
    REQUIRE_THROWS_WITH(csv::IndexedCSV{input.filename}, std::string(error.context));
#endif

    write_fixture(input, std::string("\xff\xfe", 2) + "a");
    CHECK_FALSE(csv::IndexedCSV::try_open(input.filename, error));
    CHECK(error.code == csv::CSVErrorCode::UnsupportedEncoding);
}

TEST_CASE("A single indexed record uses its separator or defaults to LF at EOF") {
    FileGuard input("tests/data/indexed-single-record.csv");
    const auto ending = GENERATE(as<std::string>{}, "", "\n", "\r", "\r\n");
    const bool header = GENERATE(false, true);
    write_fixture(input, "11,\"left\nright\"" + ending);
    csv::CSVError error;
    csv::CSVFormat format;
    REQUIRE(format.header_row(header ? 0 : -1).try_delimiter(',', error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_advance(2, error) == (header ? 0u : 1u));
    REQUIRE_FALSE(error);
    CHECK(file->complete());
    CHECK(file->newline() == (ending.empty() ? "\n" : ending));
    if (header) CHECK(file->column_names() == Fields{"11", "left\nright"});
    else CHECK(file->try_read_cell(0, 1, error) == "left\nright");
    CHECK_FALSE(error);
}

TEST_CASE("An indexed newline read failure preserves progress and prevents a partial save") {
    FileGuard input("tests/data/indexed-newline-source.csv");
    FileGuard relocated("tests/data/indexed-newline-moved.csv");
    FileGuard saved("tests/data/indexed-newline-output.csv");
    csv::CSVError error;
    csv::CSVFormat format;
    format.threading(false).header_row(0);
    REQUIRE(format.try_delimiter(',', error));
    size_t expected_rows = 1;
    SECTION("Only the header was buffered") {
        write_fixture(input, "id,note\r\n");
        expected_rows = 0;
    }
    SECTION("The first row follows a header") {
        write_fixture(input, "id,note\r\n1,first\r\n");
    }
    SECTION("The first row supplies the separator") {
        format.no_header();
        write_fixture(input, "2,second\r\n");
    }

    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    // The preview can supply rows after relocation. Detecting the
    // original separator still needs a separate read from the source.
    REQUIRE(std::rename(input.filename.c_str(), relocated.filename.c_str()) == 0);
    CHECK(file->try_advance(2, error) == expected_rows);
    REQUIRE(error.code == csv::CSVErrorCode::ReadFailed);
    CHECK(file->row_count() == expected_rows);
    CHECK_FALSE(file->complete());

    file->rebind_source(relocated.filename);
    CHECK(file->try_advance(2, error) == 0);
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    CHECK_FALSE(file->try_write(saved.filename, error));
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    CHECK_FALSE(std::ifstream(saved.filename, std::ios::binary).is_open());
}

TEST_CASE("Stale indexed positions report errors and leave the remaining row intact") {
    FileGuard input("tests/data/indexed-stale-position.csv");
    write_fixture(input, "id,note\n11,left\n22,right\n");
    csv::CSVError error;
    auto file = csv::IndexedCSV::try_open(input.filename, error);
    REQUIRE(file);
    REQUIRE(file->try_advance(3, error) == 2);
    REQUIRE(file->try_erase_row(0, error));
    const size_t stale = 1;
    const auto check_stale = [&] { REQUIRE(error.code == csv::CSVErrorCode::IndexOutOfBounds); };

    // A client can still be displaying the old last row after a deletion.
    CHECK(file->try_read_row(stale, error).empty());
    check_stale();
    CHECK(file->try_read_original_row(stale, error).empty());
    check_stale();
    CHECK(file->try_field_count(stale, error) == 0);
    check_stale();
    CHECK_FALSE(file->try_is_inserted(stale, error));
    check_stale();
    CHECK(file->try_changed_columns(stale, error).empty());
    check_stale();
    CHECK(file->try_read_cell(stale, 0, error).empty());
    check_stale();
    CHECK(file->try_read_cell(0, file->column_count(), error).empty());
    check_stale();
    CHECK_FALSE(file->try_erase_row(stale, error));
    check_stale();
    CHECK_FALSE(file->try_insert_row(stale + 1, {"outside"}, error));
    check_stale();
    CHECK_FALSE(file->try_move_row(0, stale, error));
    check_stale();
    CHECK_FALSE(file->try_move_row(stale, 0, error));
    check_stale();
    CHECK_FALSE(file->try_swap_rows(0, stale, error));
    check_stale();
    CHECK_FALSE(file->try_swap_rows(stale, 0, error));
    check_stale();
    CHECK_FALSE(file->try_set_cell(0, (std::numeric_limits<size_t>::max)(), "outside", error));
    CHECK(error.code == csv::CSVErrorCode::SizeLimitExceeded);
#if CSV_EXCEPTIONS_ENABLED
    REQUIRE_THROWS_AS(file->set_cell(0, (std::numeric_limits<size_t>::max)(), "outside"), std::length_error);
#endif
    REQUIRE(file->try_move_row(0, 0, error));
    REQUIRE(file->try_swap_rows(0, 0, error));
    CHECK(file->column_count() == 2);
    CHECK(values(file->try_read_rows(0, 2, error)) == Values{{"22", "right"}});
    CHECK_FALSE(error);
}

TEST_CASE("An in-progress index can transfer ownership between page requests") {
    FileGuard input("tests/data/indexed-page-handoff.csv");
    std::string source = "day,note\n";
    for (size_t day = 1; day <= 730; ++day)
        source += std::to_string(day) + ",entry " + std::to_string(day) + "\n";
    write_fixture(input, source);
    csv::CSVError error;
    auto initial = csv::IndexedCSV::try_open(input.filename, error);
    REQUIRE(initial);
    REQUIRE(initial->try_advance(365, error) == 365);
    REQUIRE_FALSE(error);
    csv::IndexedCSV next(std::move(*initial));
    initial.reset();
    REQUIRE(next.try_advance(365, error) == 365);
    REQUIRE_FALSE(error);
    CHECK(values(next.try_read_rows(364, 2, error)) ==
        Values{{"365", "entry 365"}, {"366", "entry 366"}});
    CHECK_FALSE(error);
    CHECK(next.try_read_cell(729, 0, error) == "730");
    CHECK_FALSE(error);
}

TEST_CASE("An uncached indexed page rejects inconsistent source bytes and can retry") {
    FileGuard input("tests/data/indexed-reload.csv");
    const std::string header = "id,note\n";
    const std::string original = header + "11,left\n22,right\r\n";
    write_fixture(input, original);
    csv::CSVError error;
    auto file = csv::IndexedCSV::try_open(input.filename, error);
    REQUIRE(file);
    // A full index scan skips the startup cache. The next read must
    // reopen the source and check the page against the stored boundaries.
    REQUIRE(file->try_advance((std::numeric_limits<size_t>::max)(), error) == 2);
    REQUIRE_FALSE(error);
    REQUIRE(file->complete());
    const auto replacement = GENERATE(as<std::string>{},
        "11,left\n22",             // Truncated source
        "11,left-22,right\r\n",    // Two records became one
        "11,le,t\n22,right\r\n",   // Extra field with unchanged byte length
        "11,le\nft22,right\r\n",   // Shorter first record
        "11,left\r\n22,right\n");  // Only the second offset changed
    CAPTURE(replacement);
    write_fixture(input, header + replacement);
    CHECK(file->try_read_rows(0, 2, error).empty());
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    CHECK(file->row_count() == 2);

    write_fixture(input, original);
    CHECK(values(file->try_read_rows(0, 2, error)) == Values{{"11", "left"}, {"22", "right"}});
    CHECK_FALSE(error);
}

TEST_CASE("A rebased editor can recover when its saved file is relocated") {
    FileGuard input("tests/data/indexed-recover-source.csv");
    FileGuard saved("tests/data/indexed-recover-saved.csv");
    FileGuard relocated("tests/data/indexed-recover-relocated.csv");
    FileGuard published("tests/data/indexed-recover-published.csv");
    write_fixture(input, "id,note\n11,first\n22,second\n");
    csv::CSVError error;
    auto file = csv::IndexedCSV::try_open(input.filename, error);
    REQUIRE(file);
    auto output = file->try_write_and_open(saved.filename, error);
    REQUIRE(output);

    // Install the rebased editor while a view still owns a row from the old source.
    const auto retained = file->try_read_row(0, error);
    REQUIRE_FALSE(error);
    *file = std::move(*output);
    // A publishing application moves the saved file before rebinding its editor.
    REQUIRE(std::rename(saved.filename.c_str(), relocated.filename.c_str()) == 0);
    REQUIRE(file->try_insert_row(0, {"added", "available offline"}, error));
    CHECK(file->try_read_rows(0, 2, error).empty());
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    CHECK(file->try_read_cell(1, 1, error).empty());
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    CHECK_FALSE(file->try_set_cell(1, 1, "uncommitted", error));
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    CHECK_FALSE(file->try_write(published.filename, error));
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);

    file->rebind_source(relocated.filename);
    REQUIRE(file->try_write(published.filename, error));
    CHECK_FALSE(error);
    CHECK(saved_bytes(published) == "id,note\nadded,available offline\n11,first\n22,second\n");
    CHECK(static_cast<Fields>(retained) == Fields{"11", "first"});
}

TEST_CASE("Indexed pages retain rows across the record and byte cache limits") {
    FileGuard input("tests/data/indexed-page-limits.csv");
    const bool wide = GENERATE(false, true);
    const std::string first = wide ? std::string(1024 * 1024, 'x') : "first";
    std::string bytes = "id,note\n0," + first + "\n";
    for (int i = 1; i <= 500; ++i) bytes += std::to_string(i) + ",item\n";
    write_fixture(input, bytes);
    csv::CSVError error;
    auto file = csv::IndexedCSV::try_open(input.filename, error);
    REQUIRE(file);
    REQUIRE(file->try_advance(0, error) == 0);
    CHECK(file->row_count() == 0);
    const size_t prefix = wide ? 2 : 500;
    REQUIRE(file->try_advance(prefix, error) == prefix);
    REQUIRE(file->try_advance(500, error) == 501 - prefix);
    REQUIRE_FALSE(error);
    const auto page = file->try_read_rows(0, 501, error);
    REQUIRE(page.size() == 501);
    CHECK(page.front().try_field(1, error).get_sv() == first);
    CHECK(page.back().try_field(0, error).get_sv() == "500");
    CHECK_FALSE(error);
}

TEST_CASE("Indexed reads distinguish a full final window from an oversized record") {
    FileGuard input("tests/data/indexed-final-window-input.csv");
    FileGuard saved("tests/data/indexed-final-window-output.csv");
    const size_t window_bytes = 512 * 1024;
    const std::string final_field(window_bytes - std::string("third,").size(), 'x');
    const auto prefix = "id,note\nfirst,short\nsecond,also short\nthird," + final_field;
    const bool oversized = GENERATE(false, true);
    write_fixture(input, oversized ? prefix + "\nfourth,unreachable\n" : prefix);
    csv::CSVError error;
    csv::CSVFormat format;
    format.header_row(0).threading(false).speculative_parallel_threads(1);
    REQUIRE(format.try_delimiter(',', error));
    REQUIRE(format.try_chunk_size(window_bytes, error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);

    const auto indexed = file->try_advance(4, error);
    if (!oversized) {
        REQUIRE_FALSE(error);
        CHECK(indexed == 3);
        CHECK(file->complete());
        CHECK(file->row_count() == 3);
        CHECK(file->try_read_cell(2, 0, error) == "third");
        CHECK(file->try_read_cell(2, 1, error) == final_field);
        CHECK_FALSE(error);
    } else {
        CHECK(indexed == 2);
        REQUIRE(error.code == csv::CSVErrorCode::RowTooLarge);
        CHECK(file->row_count() == 2);
        CHECK_FALSE(file->complete());
        CHECK(values(file->try_read_rows(0, 4, error)) == Values{
            {"first", "short"}, {"second", "also short"}});
        REQUIRE_FALSE(error);
        CHECK(file->try_advance(1, error) == 0);
        CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
        CHECK_FALSE(file->try_write(saved.filename, error));
        CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
        CHECK_FALSE(file->try_write_and_open(saved.filename, error));
        CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
        CHECK_FALSE(file->try_write_and_open(saved.filename, error,
            [](csv::SaveStage, size_t, size_t) {}));
        CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
        CHECK_FALSE(std::ifstream(saved.filename, std::ios::binary).is_open());
    }
}

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("Throwing indexed reads preview current and original rows after reordering") {
    FileGuard input("tests/data/indexed-throwing-preview.csv");
    write_fixture(input, "id,note\n1,first\n2,before\n3,third\n4,last\n");
    csv::CSVFormat format;
    format.header_row(0).delimiter(',');
    csv::IndexedCSV file(input.filename, format);
    REQUIRE(file.advance(5) == 4);

    file.move_row(1, 3);
    file.set_cell(3, 1, "edited");
    const auto moved_original = file.read_original_row(3);
    const auto moved_current = file.read_row(3);
    CHECK(static_cast<Fields>(moved_original) == Fields{"2", "before"});
    CHECK(static_cast<Fields>(moved_current) == Fields{"2", "edited"});
    CHECK(moved_current.byte_offset() == moved_original.byte_offset());

    // Undo the move, keeping the cell edit on the same record.
    file.move_row(3, 1);
    file.insert_row(1, {"5", "added"});
    file.swap_rows(2, 1);
    CHECK(file.is_inserted(2));
    CHECK(file.field_count(2) == 2);
    CHECK(file.read_original_row(2).empty());
    REQUIRE_THROWS_AS(file.read_original_row(file.row_count()), std::runtime_error);
    CHECK(values(file.read_original_rows(0, 5)) == Values{
        {"1", "first"}, {"2", "before"}, {}, {"3", "third"}, {"4", "last"}});
    CHECK(values(file.read_rows(0, 5)) == Values{
        {"1", "first"}, {"2", "edited"}, {"5", "added"}, {"3", "third"}, {"4", "last"}});
}
#endif
