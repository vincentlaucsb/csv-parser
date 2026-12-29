#include "csv_document.hpp"
#include "fixtures.hpp"

#include <algorithm>
#include <cstdio>
#include <limits>
#include <utility>

#if defined(__linux__)
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#endif

using namespace csv_test::document;

TEST_CASE("Checked indexed writes preserve existing destinations and reset the index on a new file") {
    FileGuard input("tests/data/indexed-checked-input.csv");
    FileGuard saved("tests/data/indexed-checked-output.csv");
    const std::string original = "a,b\n1,2\n3,4\n";
    write_fixture(input, original);
    csv::CSVFormat format;
    csv::CSVError error;
    REQUIRE(format.header_row(0).try_delimiter(',', error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE_FALSE(error);
    REQUIRE(file->try_advance(1, error) == 1);
    REQUIRE_FALSE(error);
    CHECK_FALSE(file->try_set_cell(1, 0, "outside indexed range", error));
    CHECK(error);
    REQUIRE(file->try_set_cell(0, 0, "updated", error));
    REQUIRE_FALSE(error);
    CHECK_FALSE(file->try_write(input.filename, error));
    REQUIRE(error);
    CHECK(saved_bytes(input) == original);
    auto rebased = file->try_write_and_open(saved.filename, error);
    REQUIRE(rebased);
    REQUIRE_FALSE(error);
    CHECK(rebased->complete());
    CHECK(rebased->row_count() == 2);
    CHECK(rebased->try_changed_columns(0, error).empty());
    CHECK(rebased->try_read_cell(0, 0, error) == "updated");
    CHECK(rebased->try_read_cell(1, 1, error) == "4");
    CHECK_FALSE(error);
}

TEST_CASE("Appending the first data row respects the original header terminator") {
    FileGuard input("tests/data/indexed-header-only.csv");
    FileGuard saved("tests/data/indexed-header-appended.csv");
    const auto ending = GENERATE(as<std::string>{}, "", "\r", "\n", "\r\n");
    write_fixture(input, "id,name" + ending);
    csv::CSVFormat format;
    csv::CSVError error;
    REQUIRE(format.header_row(0).try_delimiter(',', error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    file->try_advance(16, error);
    REQUIRE_FALSE(error);
    REQUIRE(file->complete());
    REQUIRE(file->try_insert_row(0, {"1", "sample"}, error));
    REQUIRE(file->try_write(saved.filename, error));
    CHECK(saved_bytes(saved) == "id,name" + (ending.empty() ? "\n" : ending) + "1,sample" + ending);
}

TEST_CASE("The first inserted row stays separate from a quoted header at EOF") {
    FileGuard input("tests/data/document-open-header.csv");
    FileGuard saved("tests/data/document-open-header-saved.csv");
    const bool preamble = GENERATE(false, true);
    const std::string prefix = preamble ? "\xef\xbb\xbfReport\r\nid;" : "id;";
    const char quote = preamble ? '\'' : '"';
    const auto suffix = GENERATE_COPY(as<std::string>{}, "", "\n", "\r", "\r\n",
        std::string(2, quote), std::string(1, quote));
    CAPTURE(preamble, suffix);
    write_fixture(input, prefix + quote + "name" + suffix);
    csv::CSVFormat format;
    csv::CSVError error;
    REQUIRE(format.header_row(preamble ? 1 : 0).try_delimiter(';', error));
    REQUIRE(format.try_quote(quote, error));
    auto doc = csv::Document::try_create(input.filename, error, format);
    REQUIRE(doc);
    const Fields labels = doc->columns();
    const Values expected{{"1", "new;value"}};
    REQUIRE(doc->try_insert_row(0, expected.front(), error));
    auto rebased = doc->try_write_and_open(saved.filename, error);
    REQUIRE(rebased);
    CHECK(values(rebased->try_read_rows(0, 1, error)) == expected);
    REQUIRE_FALSE(error);
    auto reopened = csv::Document::try_create(saved.filename, error, format);
    REQUIRE(reopened);
    CHECK(reopened->columns() == labels);
    check_saved_rows(saved, format, expected);
}

TEST_CASE("A missing header must not consume the first inserted data row") {
    FileGuard input("tests/data/document-no-header-record.csv");
    FileGuard saved("tests/data/document-no-header-record-saved.csv");
    csv::CSVFormat format;
    csv::CSVError error;
    REQUIRE(format.header_row(0).try_delimiter(',', error));
    format.variable_columns(csv::VariableColumnPolicy::KEEP);
    const auto prefix = GENERATE(as<std::string>{}, "", "\xef\xbb\xbf");
    write_fixture(input, prefix);
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    const Fields row = GENERATE(Fields{}, Fields{"1", "new"});
    REQUIRE(file->try_insert_row(0, row, error));
    auto rebased = file->try_write_and_open(saved.filename, error);
    REQUIRE(rebased);
    CHECK(values(rebased->try_read_rows(0, 1, error)) == Values{row});
    REQUIRE_FALSE(error);
    check_saved_rows(saved, format, {row});
}

TEST_CASE("A missing preamble or header cannot turn an inserted row into metadata") {
    FileGuard input("tests/data/document-short-preamble.csv");
    FileGuard saved("tests/data/document-short-preamble-saved.csv");
    write_fixture(input, "report\n");
    csv::CSVFormat format;
    csv::CSVError error;
    REQUIRE(format.header_row(GENERATE(1, 2)).try_delimiter(',', error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_insert_row(0, {"first", "row"}, error));
    CHECK_FALSE(file->try_write(saved.filename, error));
    CHECK(error.code == csv::CSVErrorCode::InvalidFormat);
    CHECK_FALSE(std::ifstream(saved.filename).good());
    CHECK(file->try_read_cell(0, 1, error) == "row");
    CHECK_FALSE(error);
}

TEST_CASE("Moving the EOF row preserves balanced quotes and repairs an open quote") {
    FileGuard input("tests/data/indexed-unclosed-eof.csv");
    FileGuard saved("tests/data/indexed-unclosed-reordered.csv");
    const auto tail = GENERATE(as<std::string>{}, "third,last", "\"third\",\"last\"", "third,\"last");
    write_fixture(input, "first,1\nsecond,2\n" + tail);
    csv::CSVFormat format;
    csv::CSVError error;
    REQUIRE(format.no_header().try_delimiter(',', error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_advance(4, error) == 3);
    REQUIRE_FALSE(error);
    // Moving the first row leaves the EOF row at the end of a clean run.
    // Moving the last row instead isolates it at the start of the file.
    const bool move_first = GENERATE(false, true);
    REQUIRE(file->try_move_row(move_first ? 0 : 2, move_first ? 2 : 0, error));
    const auto rebased = file->try_write_and_open(saved.filename, error);
    REQUIRE(rebased);
    REQUIRE_FALSE(error);
    const auto encoded = tail == "third,\"last" ? "third,last" : tail;
    CHECK(saved_bytes(saved) == (move_first ? "second,2\n" + encoded + "\nfirst,1" :
        encoded + "\nfirst,1\nsecond,2"));
    const auto expected = move_first ? Values{{"second", "2"}, {"third", "last"}, {"first", "1"}} :
        Values{{"third", "last"}, {"first", "1"}, {"second", "2"}};
    CHECK(values(rebased->try_read_rows(0, expected.size(), error)) == expected);
    REQUIRE_FALSE(error);

    check_saved_rows(saved, format, expected);
}

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("A BOM-like field moved to byte zero survives saving and reopening") {
    FileGuard input("tests/data/indexed-bom-field.csv");
    FileGuard saved("tests/data/indexed-bom-moved.csv");
    const auto value = GENERATE(as<std::string>{}, "\xEF\xBB\xBFsecond", "\xFF\xFEsecond", "\xFE\xFFsecond");
    write_fixture(input, "first\n" + value + "\n");
    csv::CSVFormat format;
    format.no_header().delimiter(',');
    csv::IndexedCSV file(input.filename, format);
    file.advance(3);
    file.move_row(1, 0);
    const auto rebased = file.write_and_open(saved.filename);
    CHECK(saved_bytes(saved) == "\"" + value + "\"\nfirst\n");
    CHECK(rebased->read_cell(0, 0) == value);
    csv::IndexedCSV reopened(saved.filename, format);
    reopened.advance(3);
    REQUIRE_FALSE(reopened.has_bom());
    CHECK(reopened.read_cell(0, 0) == value);
    CHECK(reopened.read_cell(1, 0) == "first");
    check_saved_rows(saved, format, {{value}, {"first"}});
}

TEST_CASE("Reverting an indexed edit restores a clean raw record") {
    FileGuard input("tests/data/indexed-revert.csv");
    FileGuard saved("tests/data/indexed-reverted.csv");
    const std::string bytes = "id,note\r\n\"001\",\"original\"\r\n";
    write_fixture(input, bytes);
    csv::CSVFormat format;
    format.header_row(0).delimiter(',');
    csv::IndexedCSV file(input.filename, format);
    file.advance(1);
    file.set_cell(0, 1, "original");
    CHECK(file.changed_columns(0).empty());
    file.set_cell(0, 1, "changed");
    file.set_cell(0, 1, "original");
    CHECK(file.changed_columns(0).empty());
    file.write(saved.filename);
    CHECK(saved_bytes(saved) == bytes);
}

TEST_CASE("Indexed pages and sparse edits preserve row identity across late wide records") {
    FileGuard input("tests/data/indexed-order-input.csv");
    FileGuard saved("tests/data/indexed-order-output.csv");
    write_fixture(input, "Column 3,Notes\r\nfirst,\"two\r\nlines\"\r\nshort\r\nlast,plain,surplus\r\n");
    csv::CSVFormat format;
    format.header_row(0).delimiter(',').variable_columns(csv::VariableColumnPolicy::KEEP);
    csv::IndexedCSV file(input.filename, format);
    file.advance(1);
    REQUIRE_FALSE(file.complete());
    REQUIRE(file.row_count() == 1);
    CHECK(file.read_cell(0, 1) == "two\r\nlines");
    file.set_cell(0, 1, "updated,\nmultiline");
    while (!file.complete()) file.advance(1);
    CHECK(file.column_names() == std::vector<std::string>{"Column 3", "Notes"});
    CHECK(file.column_count() == 3);
    CHECK(file.field_count(1) == 1);
    file.move_row(0, 2);
    file.insert_row(1, {"inserted", "extra"});
    file.erase_row(0);
    file.write(saved.filename);

    csv::CSVReader reader(saved.filename, format);
    REQUIRE(reader.get_col_names() == std::vector<std::string>{"Column 3", "Notes"});
    std::vector<std::vector<std::string>> rows;
    for (auto& row : reader) rows.emplace_back(static_cast<std::vector<std::string>>(row));
    CHECK(rows == std::vector<std::vector<std::string>>{
        {"inserted", "extra"}, {"last", "plain", "surplus"}, {"first", "updated,\nmultiline"}});
}

TEST_CASE("Indexed save preserves unchanged bytes on both sides of a sparse edit") {
    FileGuard input("tests/data/indexed-raw-input.csv");
    FileGuard saved("tests/data/indexed-raw-output.csv");
    const std::string prefix = "\xef\xbb\xbf\"A\";B\r\n\"left\";001\r\n";
    const std::string suffix = "\"right\";\"two\r\nlines\"";
    write_fixture(input, prefix + "middle;before\r\n" + suffix);
    csv::CSVFormat format;
    format.header_row(0).delimiter(';');
    csv::IndexedCSV file(input.filename, format);
    file.advance(2);
    file.set_cell(1, 1, "a;longer value");
    file.write(saved.filename);
    const auto output = saved_bytes(saved);
    REQUIRE(output.size() >= prefix.size() + suffix.size());
    CHECK(output.substr(0, prefix.size()) == prefix);
    CHECK(output.substr(output.size() - suffix.size()) == suffix);
    csv::CSVReader reader(saved.filename, format);
    csv::CSVRow row;
    REQUIRE(reader.read_row(row));
    REQUIRE(reader.read_row(row));
    CHECK(row[1].get<std::string>() == "a;longer value");
}
#endif

TEST_CASE("A relocated blank LF record survives a lone CR separator") {
    FileGuard input("tests/data/indexed-blank-lf-input.csv");
    FileGuard saved("tests/data/indexed-blank-lf-saved.csv");
    write_fixture(input, "id\nfirst\rsecond\n\nlast\n");
    csv::CSVFormat format;
    csv::CSVError error;
    format.header_row(0).variable_columns(csv::VariableColumnPolicy::KEEP);
    REQUIRE(format.try_delimiter(',', error));
    const auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_advance(5, error) == 4);
    REQUIRE_FALSE(error);
    REQUIRE(file->try_move_row(2, 1, error));

    const auto rebased = file->try_write_and_open(saved.filename, error);
    REQUIRE(rebased);
    REQUIRE_FALSE(error);
    CHECK(rebased->complete());
    CHECK(rebased->row_count() == 4);
    CHECK(saved_bytes(saved) == "id\nfirst\r\n\nsecond\nlast\n");
    const Values expected{{"first"}, {}, {"second"}, {"last"}};
    const auto page = rebased->try_read_rows(0, expected.size(), error);
    REQUIRE_FALSE(error);
    REQUIRE(values(page) == expected);
    CHECK(page[1].byte_offset() == 10);

    check_saved_rows(saved, format, expected);
}

TEST_CASE("Indexed saves reject fields the resolved dialect cannot represent") {
    FileGuard input("tests/data/indexed-unrepresentable-input.csv");
    FileGuard failed_write("tests/data/indexed-unrepresentable-write.csv");
    FileGuard failed_rebase("tests/data/indexed-unrepresentable-rebase.csv");
    FileGuard saved("tests/data/indexed-unrepresentable-recovery.csv");
    const std::string original = "id,note\n1,plain\n2,other\n";
    write_fixture(input, original);
    csv::CSVError error;
    csv::CSVFormat format;
    REQUIRE(format.header_row(0).try_delimiter(',', error));
    std::string unrepresentable;
    SECTION("Configured trim characters at the field boundary") {
        REQUIRE(format.try_trim({' '}, error));
        unrepresentable = GENERATE(" padded", "padded ");
    }
    SECTION("A delimiter in a field with quoting disabled") {
        format.quote(false);
        unrepresentable = "comma,inside";
    }

    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_advance(1, error) == 1);
    REQUIRE_FALSE(error);
    REQUIRE(file->try_set_cell(0, 1, unrepresentable, error));
    CHECK_FALSE(file->try_write(failed_write.filename, error));
    REQUIRE(error.code == csv::CSVErrorCode::InvalidFormat);
    CHECK_FALSE(file->try_write_and_open(failed_rebase.filename, error));
    CHECK(error.code == csv::CSVErrorCode::InvalidFormat);
    CHECK(saved_bytes(input) == original);
    CHECK(file->try_read_cell(0, 1, error) == unrepresentable);
    REQUIRE_FALSE(error);

    REQUIRE(file->try_set_cell(0, 1, "recovered", error));
    const auto recovered = file->try_write_and_open(saved.filename, error);
    REQUIRE(recovered);
    REQUIRE_FALSE(error);
    CHECK(saved_bytes(saved) == "id,note\n1,recovered\n2,other\n");
    CHECK(values(recovered->try_read_rows(0, 2, error)) == Values{
        {"1", "recovered"}, {"2", "other"}});
    CHECK_FALSE(error);
}

TEST_CASE("Appending to a headerless file uses its original record separator") {
    FileGuard input("tests/data/indexed-headerless-append-source.csv");
    FileGuard saved("tests/data/indexed-headerless-append-saved.csv");
    const std::string separator = GENERATE(as<std::string>{}, "\r", "\r\n");
    write_fixture(input, "old|literal\"quote" + separator + "tail|untouched");
    csv::CSVFormat format;
    csv::CSVError error;
    format.no_header().quote(false);
    REQUIRE(format.try_delimiter('|', error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_advance(3, error) == 2);
    REQUIRE_FALSE(error);
    CHECK(file->newline() == separator);
    CHECK(file->quote() == '\0');
    REQUIRE(file->try_insert_row(2, {"new", "literal\"quote"}, error));
    REQUIRE(file->try_write(saved.filename, error));
    CHECK(saved_bytes(saved) == "old|literal\"quote" + separator +
        "tail|untouched" + separator + "new|literal\"quote");
    check_saved_rows(saved, format, {{"old", "literal\"quote"}, {"tail", "untouched"},
        {"new", "literal\"quote"}});
}

TEST_CASE("Deleting the last row and rebasing preserves the header and resets the width") {
    FileGuard input("tests/data/indexed-clear-input.csv");
    FileGuard cleared("tests/data/indexed-clear-header.csv");
    FileGuard saved("tests/data/indexed-clear-repopulated.csv");
    const std::string header = "\xef\xbb\xbf" "id;note\r";
    write_fixture(input, header + "11;original;extra\r");
    csv::CSVFormat format;
    csv::CSVError error;
    format.header_row(0).variable_columns(csv::VariableColumnPolicy::KEEP);
    REQUIRE(format.try_delimiter(';', error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_advance(2, error) == 1);
    REQUIRE(file->try_erase_row(0, error));
    CHECK(file->column_count() == 3);
    auto empty = file->try_write_and_open(cleared.filename, error);
    REQUIRE(empty);
    CHECK(saved_bytes(cleared) == header);
    CHECK(empty->row_count() == 0);
    CHECK(empty->column_count() == 2);
    CHECK(empty->newline() == "\r");
    REQUIRE(empty->try_insert_row(0, {"22", "new"}, error));
    REQUIRE(empty->try_write(saved.filename, error));
    CHECK(saved_bytes(saved) == header + "22;new\r");
    check_saved_rows(saved, format, {{"22", "new"}});
}

TEST_CASE("An empty headerless file can be saved and then populated") {
    FileGuard input("tests/data/indexed-empty-source.csv");
    FileGuard empty("tests/data/indexed-empty-saved.csv");
    FileGuard populated("tests/data/indexed-empty-populated.csv");
    write_fixture(input, "");
    csv::CSVFormat format;
    csv::CSVError error;
    REQUIRE(format.no_header().try_delimiter(',', error));
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    auto rebased = file->try_write_and_open(empty.filename, error);
    REQUIRE(rebased);
    REQUIRE_FALSE(error);
    CHECK(rebased->complete());
    CHECK(rebased->row_count() == 0);
    CHECK(saved_bytes(empty).empty());
    REQUIRE(rebased->try_insert_row(0, {"first", "value"}, error));
    REQUIRE(rebased->try_write(populated.filename, error));
    check_saved_rows(populated, format, {{"first", "value"}});
}

#if defined(__linux__)
TEST_CASE("An indexed source must be seekable even when it opens successfully") {
    FileGuard pipe("tests/data/indexed-nonseekable.csv");
    REQUIRE(mkfifo(pipe.filename.c_str(), 0600) == 0);
    // On Linux a read/write opener keeps the FIFO open without waiting
    // for a peer. The editor can open the path but cannot seek to EOF.
    std::fstream peer(pipe.filename, std::ios::in | std::ios::out);
    REQUIRE(peer.is_open());
    csv::CSVError error;
    CHECK_FALSE(csv::IndexedCSV::try_open(pipe.filename, error));
    CHECK(error.code == csv::CSVErrorCode::OpenFailed);
    CHECK(std::string(error.context).find(pipe.filename) != std::string::npos);
}

namespace {
    template<typename Save>
    void with_limited_output(const Save& save) {
        // Restore the process limit and signal disposition before Catch
        // reports the result or gcov writes coverage data.
        struct rlimit previous;
        REQUIRE(getrlimit(RLIMIT_FSIZE, &previous) == 0);
        struct sigaction ignore = {};
        ignore.sa_handler = SIG_IGN;
        sigemptyset(&ignore.sa_mask);
        struct sigaction previous_signal;
        REQUIRE(sigaction(SIGXFSZ, &ignore, &previous_signal) == 0);
        struct Restore {
            struct rlimit size;
            struct sigaction signal;
            ~Restore() {
                setrlimit(RLIMIT_FSIZE, &size);
                sigaction(SIGXFSZ, &signal, nullptr);
            }
        } restore{previous, previous_signal};
        struct rlimit limited = previous;
        limited.rlim_cur = 32;
        if (setrlimit(RLIMIT_FSIZE, &limited) != 0) FAIL("Could not limit output size");
        save();
    }
}

TEST_CASE("A failed destination write preserves the editor and permits saving elsewhere") {
    FileGuard input("tests/data/indexed-file-limit-input.csv");
    FileGuard partial("tests/data/indexed-file-limit-partial.csv");
    FileGuard retry("tests/data/indexed-file-limit-retry.csv");
    std::string original_field = "original";
    std::string edit;
    SECTION("Small buffered edit") { edit.assign(128, 'x'); }
    SECTION("Large edited record") { edit.assign(128 * 1024, 'x'); }
    SECTION("Unchanged source range") { original_field.assign(128 * 1024, 'y'); }
    const std::string original = "id,note\n1," + original_field + "\n";
    write_fixture(input, original);
    csv::CSVError error;
    csv::CSVFormat format;
    format.threading(false);
    auto file = csv::IndexedCSV::try_open(input.filename, error, std::move(format));
    REQUIRE(file);
    REQUIRE(file->try_advance(2, error) == 1);
    if (!edit.empty()) REQUIRE(file->try_set_cell(0, 1, edit, error));

    std::unique_ptr<csv::IndexedCSV> result;
    with_limited_output([&] { result = file->try_write_and_open(partial.filename, error); });
    REQUIRE_FALSE(result);
    REQUIRE(error.code == csv::CSVErrorCode::WriteFailed);
    CHECK(saved_bytes(input) == original);
    REQUIRE(file->try_write(retry.filename, error));
    CHECK(saved_bytes(retry) == (edit.empty() ? original : "id,note\n1," + edit + "\n"));
}

TEST_CASE("A full destination cannot publish a partially projected document") {
    FileGuard input("tests/data/document-limit.csv");
    FileGuard partial("tests/data/document-limit-partial.csv");
    FileGuard retry("tests/data/document-limit-retry.csv");
    write_fixture(input, "id,name\n1,Ada\n");
    csv::CSVError error;
    auto doc = csv::Document::try_create(input.filename, error);
    REQUIRE(doc);
    std::string label = "note";
    std::string value = "ok";
    SECTION("Buffered output fails on close") { value.assign(128, 'x'); }
    SECTION("A large column label fails during header output") { label.assign(128 * 1024, 'y'); }
    SECTION("A large default fails during row output") { value.assign(128 * 1024, 'z'); }
    REQUIRE(doc->try_append_column(label, value, error));
    std::unique_ptr<csv::Document> result;
    with_limited_output([&] { result = doc->try_write_and_open(partial.filename, error); });
    CHECK_FALSE(result);
    REQUIRE(error.code == csv::CSVErrorCode::WriteFailed);
    CHECK(saved_bytes(input) == "id,name\n1,Ada\n");
    REQUIRE(doc->try_write(retry.filename, error));
    CHECK(saved_bytes(retry) == "id,name," + label + "\n1,Ada," + value + "\n");
}
#endif

TEST_CASE("An interrupted source copy cannot publish a partial index") {
    FileGuard input("tests/data/indexed-copy-input.csv");
    FileGuard partial("tests/data/indexed-copy-partial.csv");
    FileGuard retry("tests/data/indexed-copy-retry.csv");
    std::string original = "id,note\n1,one\n2,two";
    std::string truncated;
    csv::CSVFormat format;
    csv::CSVError error;
    REQUIRE(format.header_row(0).try_delimiter(',', error));
    bool move_last = false;
    SECTION("Reading the last byte of a header-only file") { original = "id,note"; }
    SECTION("Copying the header") { truncated = "id,"; }
    SECTION("Reading the first data byte after a lone CR header terminator") {
        original = "id,note\r1,one\r2,two";
        truncated = "id,note\r";
    }
    SECTION("Copying a clean run") { truncated = "id,note\n1,one\n"; }
    SECTION("Checking for a BOM when a later row becomes the first") {
        format.no_header();
        move_last = true;
    }
    SECTION("Inspecting the unterminated final record before moving it") {
        truncated = "id,note\n1,one\n";
        move_last = true;
    }
    write_fixture(input, original);
    auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    const auto count = file->try_advance(10, error);
    REQUIRE_FALSE(error);
    REQUIRE(file->complete());
    if (move_last) REQUIRE(file->try_move_row(count - 1, 0, error));
    write_fixture(input, truncated);
    CHECK_FALSE(file->try_write_and_open(partial.filename, error));
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    CHECK(file->row_count() == count);
    write_fixture(input, original);
    auto restored = file->try_write_and_open(retry.filename, error);
    REQUIRE(restored);
    CHECK(restored->row_count() == count);
    if (move_last) CHECK(restored->try_read_cell(0, 0, error) == "2");
    else CHECK(saved_bytes(retry) == original);
    CHECK_FALSE(error);
}

TEST_CASE("Indexed saves keep custom dialect and record boundaries through rebasing") {
    FileGuard input("tests/data/indexed-custom-input.csv");
    FileGuard saved("tests/data/indexed-custom-first-save.csv");
    FileGuard resaved("tests/data/indexed-custom-second-save.csv");
    const std::string prefix = "\xef\xbb\xbf" "Report;2026\n'Name'\n";
    write_fixture(input, prefix + "left\rright\n'comma;literal';tail\nfinal");
    csv::CSVFormat format;
    csv::CSVError error;
    format.header_row(1).variable_columns(csv::VariableColumnPolicy::KEEP);
    REQUIRE(format.try_delimiter(';', error));
    REQUIRE(format.try_quote('\'', error));
    const auto file = csv::IndexedCSV::try_open(input.filename, error, format);
    REQUIRE(file);
    REQUIRE(file->try_advance(5, error) == 4);
    REQUIRE_FALSE(error);
    REQUIRE(file->try_insert_row(1, {}, error));
    REQUIRE(file->try_move_row(4, 2, error));
    REQUIRE(file->try_set_cell(3, 0, "", error));

    const auto rebased = file->try_write_and_open(saved.filename, error);
    REQUIRE(rebased);
    REQUIRE_FALSE(error);
    CHECK(rebased->has_bom());
    CHECK(rebased->column_names() == Fields{"Name"});
    CHECK(rebased->delimiter() == ';');
    CHECK(rebased->quote() == '\'');
    CHECK(rebased->newline() == "\n");
    CHECK(saved_bytes(saved) == prefix + "left\r\n\nfinal\n''\n'comma;literal';tail");
    const Values expected{{"left"}, {}, {"final"}, {""}, {"comma;literal", "tail"}};
    CHECK(values(rebased->try_read_rows(0, expected.size(), error)) == expected);
    REQUIRE_FALSE(error);

    REQUIRE(rebased->try_set_cell(2, 0, "O'Brien;note", error));
    REQUIRE(rebased->try_write(resaved.filename, error));
    CHECK(saved_bytes(resaved) ==
        prefix + "left\r\n\n'O''Brien;note'\n''\n'comma;literal';tail");
    auto edited = expected;
    edited[2][0] = "O'Brien;note";
    check_saved_rows(resaved, format, edited);
}

TEST_CASE("Save progress reports only completed portions of clean runs and sparse edits") {
    FileGuard input("tests/data/indexed-progress-sparse.csv");
    FileGuard saved("tests/data/indexed-progress-sparse-out.csv");
    std::string bytes = "id,note\n";
    const size_t count = 8193;
    for (size_t i = 0; i < count; ++i) bytes += std::to_string(i) + ",original\n";
    write_fixture(input, bytes);
    csv::CSVError error;
    auto file = csv::IndexedCSV::try_open(input.filename, error);
    REQUIRE(file);
    REQUIRE(file->try_advance(count + 1, error) == count);
    REQUIRE(file->complete());
    std::vector<size_t> positions;
    const auto observe = [&](csv::SaveStage stage, size_t done, size_t total) {
        REQUIRE(stage == csv::SaveStage::Writing);
        CHECK(total == count);
        positions.push_back(done);
    };
    const auto boundary = bytes.find("4096,original");
    SECTION("A clean copy stops after the first progress interval and can retry") {
        FileGuard partial("tests/data/indexed-progress-partial.csv");
        const auto prefix = bytes.substr(0, boundary);
        write_fixture(input, prefix);
        CHECK_FALSE(file->try_write_and_open(partial.filename, error, observe));
        CHECK(error.code == csv::CSVErrorCode::ReadFailed);
        CHECK(positions == std::vector<size_t>{0, 4096});
        CHECK(saved_bytes(partial) == prefix);
        positions.clear();
        write_fixture(input, bytes);
    }
    SECTION("A sparse edit separates clean runs") {
        REQUIRE(file->try_set_cell(4096, 1, "edited", error));
        bytes.replace(boundary, sizeof("4096,original") - 1, "4096,edited");
    }
    auto saved_file = file->try_write_and_open(saved.filename, error, observe);
    REQUIRE(saved_file);
    REQUIRE(positions.size() >= 3);
    CHECK(positions.front() == 0);
    CHECK(positions.back() == count);
    CHECK(std::is_sorted(positions.begin(), positions.end()));
    CHECK(saved_bytes(saved) == bytes);
    CHECK(saved_file->try_read_cell(4097, 0, error) == "4097");
    CHECK_FALSE(error);
}
