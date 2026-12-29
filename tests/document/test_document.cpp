#include "csv_document.hpp"
#include "indexed_data_frame.hpp"
#include "fixtures.hpp"

#include <cstdio>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <type_traits>
#include <utility>

using namespace csv_test::document;

static_assert(std::is_same<csv::Document, csv::IndexedDataFrame<>>::value,
    "The original DataFrame spelling must remain interchangeable with Document");
static_assert(std::is_same<csv::Document, csv::IndexedCSVEditor>::value,
    "IndexedCSVEditor must retain the Document API");

namespace {
    template<typename Frame>
    void exercise_dataframe(Frame& frame) {
        csv::CSVError error;
        auto row = frame.try_at(0, error);
        REQUIRE_FALSE(error);
        auto cell = row.try_field("name", error);
        REQUIRE_FALSE(error);
        REQUIRE(cell.try_assign("alpha", error));
        CHECK(cell.get_sv() == "alpha");
        CHECK(row.try_field("name", error).get_sv() == "alpha");
        REQUIRE(frame.try_insert_column(1, "status", "pending", error));
        REQUIRE(frame.try_insert_row(1, {"Bob", "active", "2"}, error));
        CHECK(frame.try_n_rows(error) == 3);
        CHECK_FALSE(error);
        CHECK(frame.try_at(2, error).try_field(1, error).get_sv() == "pending");
        REQUIRE_FALSE(error);
        std::ostringstream out;
        auto writer = csv::make_csv_writer(out);
        REQUIRE(writer.try_write_frame(frame, error));
        REQUIRE(writer.try_flush(error));
        CHECK(out.str() == "name,status,id\nalpha,pending,1\nBob,active,2\nSue,pending,3\n");
        const Frame& read_only = frame;
        auto borrowed = read_only.try_at(1, error).try_field(0, error);
        REQUIRE_FALSE(error);
        CHECK_FALSE(borrowed.try_assign("no change", error));
        CHECK(error.code == csv::CSVErrorCode::ReadOnlyProxy);
    }
}

TEST_CASE("Eager and indexed frames share checked positional operations and CSVWriter") {
    FileGuard input("tests/data/frame-conformance.csv");
    write_fixture(input, "name,id\nAnn,1\nSue,3\n");
    csv::CSVError error;
    SECTION("Memory") {
        auto frame = csv::DataFrame<>::try_create(input.filename, error);
        REQUIRE(frame);
        exercise_dataframe(*frame);
    }
    SECTION("File") {
        auto frame = csv::Document::try_create(input.filename, error);
        REQUIRE(frame);
        exercise_dataframe(*frame);
    }
}

TEST_CASE("Document page reload keeps escaped quotes across SIMD lanes in a custom dialect") {
    FileGuard input("tests/data/document-dialect-page.csv");
    csv::CSVError error;
    csv::CSVFormat format;
    format.header_row(0);
    REQUIRE(format.try_delimiter(';', error));
    REQUIRE(format.try_quote('\'', error));

    // Reloading the page consumes its first row before the SIMD scan.
    // The doubled quote spans bytes 63 and 64 of the remaining input.
    const std::string left(60, 'x');
    const std::string tail(70, 'y');
    write_fixture(input, "id;note\r\n1;start\r\n2;'" + left +
        "'';next\r\nline'\r\n3;" + tail + "\r\n");
    const Values expected{{"1", "start"}, {"2", left + "';next\r\nline"}, {"3", tail}};
    check_saved_rows(input, format, expected);

    auto doc = csv::Document::try_create(input.filename, error, format);
    REQUIRE(doc);
    REQUIRE(doc->try_n_rows(error) == expected.size());
    REQUIRE_FALSE(error);
    const auto page = doc->try_read_rows(0, expected.size(), error);
    REQUIRE_FALSE(error);
    CHECK(values(page) == expected);
}

TEST_CASE("Indexed frame reads only requested rows and retains evicted fields independently") {
    FileGuard input("tests/data/frame-pages.csv");
    {
        std::ofstream out(input.filename, std::ios::binary);
        out << "id,label\n";
        for (size_t i = 0; i < 500000; ++i)
            out << i << ",distinct value " << i << '\n';
        REQUIRE(out.good());
    }
    csv::CSVError error;
    auto frame = csv::Document::try_create(input.filename, error);
    REQUIRE(frame);
    CHECK(frame->available_rows() == 0);
    CHECK_FALSE(frame->try_empty(error));
    CHECK(frame->available_rows() == 1);
    auto row = frame->try_at(12, error);
    auto cell = frame->try_at(42, error).try_field("label", error);
    REQUIRE_FALSE(error);
    CHECK(frame->available_rows() == 43);
    REQUIRE(frame->try_read_rows(5000, 10, error).size() == 10);
    CHECK(frame->available_rows() == 5010);
    CHECK_FALSE(frame->complete());
    CHECK(frame->try_n_rows(error) == 500000);
    CHECK(frame->complete());
    REQUIRE(frame->try_read_rows(499999, 10, error).size() == 1);
    CHECK(cell.get_sv() == "distinct value 42");
    CHECK(row.try_field(1, error).get_sv() == "distinct value 12");
    REQUIRE(cell.try_assign("late edit", error));
    CHECK(frame->try_at(42, error).try_field(1, error).get_sv() == "late edit");
    CHECK_FALSE(error);
    CHECK_FALSE(frame->try_at(500000, error).is_valid());
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
}

TEST_CASE("Document progress observes long clean runs without changing the saved bytes") {
    FileGuard input("tests/data/progress-source.csv");
    FileGuard saved("tests/data/progress-output.csv");
    std::string bytes = "id,note\r\n";
    for (size_t i = 0; i < 500000; ++i)
        bytes += std::to_string(i) + ",\"two\nlines and a comma,\"\r\n";
    bytes += "500000,last";
    write_fixture(input, bytes);
    csv::CSVError error;
    auto frame = csv::Document::try_create(input.filename, error);
    REQUIRE(frame);
    CHECK(frame->source_bytes() == bytes.size());
    CHECK(frame->indexed_bytes() == 0);
    REQUIRE(frame->try_advance(1, error) == 1);
    CHECK(frame->indexed_bytes() == bytes.find("\r\n1,"));
    CHECK(frame->available_rows() == 1);
    using Stage = csv::SaveStage;
    size_t indexed = 0, written = 0;
    bool partial_scan = false, partial_write = false;
    auto result = frame->try_write_and_open(saved.filename, error, [&](Stage stage, size_t done, size_t total) {
        REQUIRE(done <= total);
        if (stage == Stage::Indexing) {
            CHECK(written == 0);
            CHECK(total == bytes.size());
            CHECK(done >= indexed);
            partial_scan |= indexed > 0 && done < total;
            indexed = done;
        } else {
            CHECK(stage == Stage::Writing);
            CHECK(indexed == bytes.size());
            CHECK(total == 500001);
            CHECK(done >= written);
            partial_write |= done > 0 && done < total;
            written = done;
        }
    });
    REQUIRE(result);
    CHECK(partial_scan);
    CHECK(partial_write);
    CHECK(written == 500001);
    CHECK(result->indexed_bytes() == bytes.size());
    CHECK(saved_bytes(saved) == bytes);
}

TEST_CASE("A failed projected save preserves the layout and permits a corrected export") {
    FileGuard input("tests/data/projected-unrepresentable.csv");
    FileGuard failed("tests/data/projected-rejected.csv");
    FileGuard saved("tests/data/projected-retry.csv");
    write_fixture(input, "id,name\n1,Ada\n");
    csv::CSVError error;
    csv::CSVFormat format;
    format.header_row(0).quote(false);
    auto doc = csv::Document::try_create(input.filename, error, format);
    REQUIRE(doc);
    const bool header = GENERATE(false, true);
    REQUIRE(doc->try_append_column(header ? "a,b" : "note", header ? "ok" : "a,b", error));
    CHECK_FALSE(doc->try_write_and_open(failed.filename, error));
    CHECK(error.code == csv::CSVErrorCode::InvalidFormat);
    CHECK(doc->n_cols() == 3);
    if (header) REQUIRE(doc->try_rename_column(2, "note", error));
    else REQUIRE(doc->try_set_cell(0, 2, "ok", error));
    REQUIRE(doc->try_write(saved.filename, error));
    CHECK(saved_bytes(saved) == "id,name,note\n1,Ada,ok\n");
}

TEST_CASE("A projected save aborts when the source vanishes after indexing") {
    FileGuard input("tests/data/projected-offline.csv");
    FileGuard moved("tests/data/projected-relocated.csv");
    FileGuard partial("tests/data/projected-incomplete.csv");
    FileGuard saved("tests/data/projected-complete.csv");
    write_fixture(input, "id,name\n1,Ada\n");
    csv::CSVError error;
    auto doc = csv::Document::try_create(input.filename, error);
    REQUIRE(doc);
    REQUIRE(doc->try_append_column("status", "ok", error));
    REQUIRE(std::rename(input.filename.c_str(), moved.filename.c_str()) == 0);
    CHECK_FALSE(doc->try_write(partial.filename, error));
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    doc->rebind_source(moved.filename);
    REQUIRE(doc->try_write(saved.filename, error));
    CHECK(saved_bytes(saved) == "id,name,status\n1,Ada,ok\n");
}

TEST_CASE("Indexed frame saves projected columns and ragged rows without materializing defaults") {
    FileGuard input("tests/data/frame-source.csv");
    FileGuard saved("tests/data/frame-output.csv");
    write_fixture(input, "\xEF\xBB\xBFname;id\r\nAnn;001\r\nSue\r\nEve;003;extra");
    csv::CSVFormat format;
    csv::CSVError error;
    REQUIRE(format.header_row(0).try_delimiter(';', error));
    auto frame = csv::Document::try_create(input.filename, error, format);
    REQUIRE(frame);
    CHECK(frame->try_advance(1, error) == 1);
    CHECK(frame->n_cols() == 2);
    REQUIRE(frame->try_insert_column(1, "state", "A;B", error));
    CHECK(frame->complete());
    CHECK(frame->n_cols() == 4);
    REQUIRE(frame->try_rename_column(3, "note", error));
    REQUIRE(frame->try_set_cell(1, 1, "quoted \"text\"", error));
    REQUIRE(frame->try_insert_row(1, {"New", "manually set", "002", ""}, error));
    REQUIRE(frame->try_move_row(1, 3, error));
    REQUIRE(frame->try_swap_rows(2, 3, error));
    REQUIRE(frame->try_erase_row(2, error));
    REQUIRE(frame->try_insert_column(0, "drop", "x", error));
    REQUIRE(frame->try_erase_column(0, error));
    const Values expected{{"Ann", "A;B", "001"}, {"Sue", "quoted \"text\""}, {"Eve", "A;B", "003", "extra"}};
    CHECK(values(frame->try_read_rows(0, 10, error)) == expected);
    std::vector<csv::SaveStage> stages;
    size_t reindexed = 0;
    auto rebased = frame->try_write_and_open(saved.filename, error,
        [&](csv::SaveStage phase, size_t done, size_t total) {
            if (stages.empty() || stages.back() != phase) stages.push_back(phase);
            CHECK(done <= total);
            if (phase == csv::SaveStage::Writing) CHECK(total == expected.size());
            if (phase == csv::SaveStage::Reindexing) reindexed = done;
        });
    REQUIRE(rebased);
    const std::vector<csv::SaveStage> expected_stages{csv::SaveStage::Writing, csv::SaveStage::Reindexing};
    CHECK(stages == expected_stages);
    CHECK(reindexed == saved_bytes(saved).size());
    CHECK(rebased->complete());
    CHECK(values(rebased->try_read_rows(0, 10, error)) == expected);
    CHECK(saved_bytes(saved) == "\xEF\xBB\xBFname;state;id;note\r\nAnn;\"A;B\";001\r\nSue;\"quoted \"\"text\"\"\"\r\nEve;\"A;B\";003;extra");
    CHECK_FALSE(frame->try_write(saved.filename, error));
    CHECK(error.code == csv::CSVErrorCode::OpenFailed);
    format.variable_columns(csv::VariableColumnPolicy::KEEP);
    check_saved_rows(saved, format, expected);
}

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("Shared DataFrame operators keep indexing incremental and preserve clean source bytes") {
    FileGuard input("tests/data/frame-sparse.csv");
    FileGuard saved("tests/data/frame-sparse-output.csv");
    write_fixture(input, "id,name\n01,\"Ann\"\n02,Bob\n03,Cam");
    csv::Document frame(input.filename);
    CHECK_FALSE(frame.empty());
    frame[1]["name"] = "B, B";
    CHECK_FALSE(frame.complete());
    CHECK(frame.available_rows() == 2);
    CHECK(frame.n_rows() == 3);
    CHECK(frame.complete());
    frame.write(saved.filename);
    CHECK(saved_bytes(saved) == "id,name\n01,\"Ann\"\n02,\"B, B\"\n03,Cam");
    // [Document Example]
    csv::Document document(input.filename);
    document[1]["name"] = "updated";
    document.insert_column(1, "status", "pending");
    document.insert_row(0, {"00", "active", "added"});
    // [Document Example]
    CHECK(document[2]["name"].get_sv() == "updated");
    CHECK(document[0][1].get_sv() == "active");
    CHECK(document.at(1)["status"].get_sv() == "pending");
    std::ostringstream out;
    auto writer = csv::make_csv_writer(out);
    writer << document;
    writer.flush();
    CHECK(out.str() == "id,status,name\n00,active,added\n01,pending,Ann\n02,pending,updated\n03,pending,Cam\n");
}
#endif

TEST_CASE("Indexed column edits honor the original header boundary") {
    FileGuard input("tests/data/frame-header.csv");
    FileGuard output("tests/data/frame-header-out.csv");
    csv::CSVError error;
    csv::CSVFormat format;
    REQUIRE(format.try_delimiter(',', error));
    SECTION("Generated suffix names leave explicit trailing blanks alone") {
        write_fixture(input, "item,\na,1\nb,2,c\n");
        auto frame = csv::Document::try_create(input.filename, error, format);
        REQUIRE(frame);
        REQUIRE(frame->try_insert_column(0, "status", "pending", error));
        REQUIRE(frame->try_write(output.filename, error));
        CHECK(saved_bytes(output) == "status,item,\npending,a,1\npending,b,2,c\n");
    }
    SECTION("Appending a column discovers all source fields first") {
        write_fixture(input, "item,id\na,1\nb,2,c\n");
        auto frame = csv::Document::try_create(input.filename, error, format);
        REQUIRE(frame);
        REQUIRE(frame->try_append_column("status", "pending", error));
        REQUIRE(frame->try_write(output.filename, error));
        CHECK(saved_bytes(output) == "item,id,,status\na,1,,pending\nb,2,c,pending\n");
    }
    SECTION("A headerless document saves no synthetic names") {
        write_fixture(input, "a,1\nb,2\n");
        auto frame = csv::Document::try_create(input.filename, error, format.no_header());
        REQUIRE(frame);
        REQUIRE(frame->try_insert_column(1, "status", "pending", error));
        auto clean = frame->try_write_and_open(output.filename, error);
        REQUIRE(clean);
        CHECK(clean->available_rows() == 2);
        CHECK(values(clean->try_read_rows(0, 2, error)) == Values{{"a", "pending", "1"}, {"b", "pending", "2"}});
        CHECK_FALSE(error);
        CHECK(saved_bytes(output) == "a,pending,1\nb,pending,2\n");
    }
    SECTION("Widening the first data row cannot turn it into a header on rebase") {
        write_fixture(input, "id,name\n1,A\n2,B,C\n");
        auto frame = csv::Document::try_create(input.filename, error);
        REQUIRE(frame);
        REQUIRE(frame->try_n_rows(error) == 2);
        REQUIRE(frame->try_rename_column(0, "item", error));
        REQUIRE(frame->try_set_cell(0, 2, "D", error));
        auto clean = frame->try_write_and_open(output.filename, error);
        REQUIRE(clean);
        CHECK(saved_bytes(output) == "item,name\n1,A,D\n2,B,C\n");
        CHECK(clean->columns() == Fields{"item", "name", ""});
        CHECK(clean->available_rows() == 2);
        const Values expected{{"1", "A", "D"}, {"2", "B", "C"}};
        CHECK(values(clean->try_read_rows(0, 2, error)) == expected);
        REQUIRE_FALSE(error);
        check_saved_rows(output, format.header_row(0).variable_columns(csv::VariableColumnPolicy::KEEP), expected);
    }
    SECTION("Reject transformations which would silently remove a preamble") {
        write_fixture(input, "metadata\nitem,id\na,1\nb,2\n");
        auto frame = csv::Document::try_create(input.filename, error, format.header_row(1));
        REQUIRE(frame);
        REQUIRE(frame->try_insert_column(1, "status", "pending", error));
        CHECK_FALSE(frame->try_write(output.filename, error));
        CHECK(error.code == csv::CSVErrorCode::UnsupportedOperation);
        CHECK_FALSE(std::ifstream(output.filename).good());
    }
    SECTION("Externally assigned labels are not a physical header") {
        write_fixture(input, "1,Ada\n");
        auto doc = csv::Document::try_create(input.filename, error, format.column_names({"id", "name"}));
        REQUIRE(doc);
        REQUIRE(doc->try_rename_column(1, "label", error));
        CHECK_FALSE(doc->try_write(output.filename, error));
        CHECK(error.code == csv::CSVErrorCode::UnsupportedOperation);
        CHECK_FALSE(std::ifstream(output.filename).good());
    }
    SECTION("A header-only file keeps its modified schema") {
        write_fixture(input, "id,name\r\n");
        auto doc = csv::Document::try_create(input.filename, error, format.header_row(0));
        REQUIRE(doc);
        REQUIRE(doc->try_append_column("status", error));
        auto saved = doc->try_write_and_open(output.filename, error);
        REQUIRE(saved);
        CHECK(saved->columns() == Fields{"id", "name", "status"});
        CHECK(saved->available_rows() == 0);
        CHECK(saved_bytes(output) == "id,name,status\r\n");
    }
}

TEST_CASE("Projecting the last record distinguishes a missing field from an empty one") {
    FileGuard input("tests/data/document-final-field.csv");
    FileGuard output("tests/data/document-final-field-out.csv");
    const bool present = GENERATE(false, true);
    write_fixture(input, present ? "id,note\n1,keep\n2," : "id,note\n1,keep\n2");
    csv::CSVError error;
    csv::CSVFormat format;
    format.header_row(0).variable_columns(csv::VariableColumnPolicy::KEEP);
    auto doc = csv::Document::try_create(input.filename, error, format);
    REQUIRE(doc);
    REQUIRE(doc->try_erase_column(0, error));
    auto saved = doc->try_write_and_open(output.filename, error);
    REQUIRE(saved);
    CHECK(saved_bytes(output) == (present ? "note\nkeep\n\"\"" : "note\nkeep\n\n"));
    const Values expected{{"keep"}, present ? Fields{""} : Fields{}};
    CHECK(values(saved->try_read_rows(0, 2, error)) == expected);
    CHECK_FALSE(error);
    check_saved_rows(output, format, expected);
}

TEST_CASE("Document export preserves sparse edits and pads short rows across pages") {
    FileGuard input("tests/data/document-export-pages.csv");
    std::string bytes = "id,label\n";
    std::string expected = bytes;
    for (size_t i = 0; i < 1200; ++i) {
        const auto id = std::to_string(i);
        const auto label = "value" + std::to_string(17 * i);
        bytes += id + (i == 500 ? "" : "," + label) + "\n";
        expected += id + "," + (i == 500 ? "" : i == 1001 ? "edited" : label) + "\n";
    }
    write_fixture(input, bytes);
    csv::CSVError error;
    auto doc = csv::Document::try_create(input.filename, error);
    REQUIRE(doc);
    REQUIRE(doc->try_set_cell(1001, 1, "edited", error));
    std::ostringstream out;
    auto writer = csv::make_csv_writer(out);
    REQUIRE(writer.try_write_frame(*doc, error));
    REQUIRE(writer.try_flush(error));
    CHECK(out.str() == expected);
}

TEST_CASE("Projected Document pages retain each original row's byte offset") {
    FileGuard input("tests/data/projected-source-offsets.csv");
    const std::string bytes = "id,name\r\n1,short\r\n2,\"two\nlines\"\r\n";
    write_fixture(input, bytes);
    csv::CSVError error;
    auto doc = csv::Document::try_create(input.filename, error);
    REQUIRE(doc);
    REQUIRE(doc->try_rename_column(1, "label", error));
    REQUIRE(doc->try_swap_rows(0, 1, error));
    REQUIRE(doc->try_insert_row(1, {"3", "new"}, error));
    REQUIRE(doc->try_set_cell(2, 1, "edited", error));

    const auto page = doc->try_read_rows(0, 3, error);
    REQUIRE_FALSE(error);
    REQUIRE(page.size() == 3);
    CHECK(page[0].byte_offset() == bytes.find("2,"));
    CHECK(page[1].byte_offset() == 0);
    CHECK(page[2].byte_offset() == bytes.find("1,"));
    for (const auto& row : page) CHECK(row.raw_length() == 0);
}

TEST_CASE("Document keeps column defaults across sparse edits to inserted rows") {
    FileGuard input("tests/data/frame-defaults.csv");
    FileGuard output("tests/data/frame-defaults-out.csv");
    write_fixture(input, "id,name\n1,A\n");
    csv::CSVError error;
    auto frame = csv::Document::try_create(input.filename, error);
    REQUIRE(frame);
    REQUIRE(frame->try_insert_row(1, {"2", "B"}, error));
    REQUIRE(frame->try_insert_row(2, {"3", "C"}, error));
    REQUIRE(frame->try_append_column("status", "pending", error));
    REQUIRE(frame->try_append_column("city", "Boston", error));
    REQUIRE(frame->try_set_cell(1, 3, "NYC", error));
    REQUIRE(frame->try_set_cell(2, 2, "", error));
    REQUIRE(frame->try_set_cell(2, 3, "LA", error));
    REQUIRE(frame->try_insert_row(3, {"4", "D", "confirmed", "Miami"}, error));
    const Values expected{{"1", "A", "pending", "Boston"}, {"2", "B", "pending", "NYC"},
        {"3", "C", "", "LA"}, {"4", "D", "confirmed", "Miami"}};
    CHECK(values(frame->try_read_rows(0, 4, error)) == expected);
    REQUIRE_FALSE(error);
    std::ostringstream out;
    auto writer = csv::make_csv_writer(out);
    REQUIRE(writer.try_write_frame(*frame, error));
    REQUIRE(writer.try_flush(error));
    CHECK(out.str() == "id,name,status,city\n1,A,pending,Boston\n2,B,pending,NYC\n3,C,,LA\n4,D,confirmed,Miami\n");
    auto saved = frame->try_write_and_open(output.filename, error);
    REQUIRE(saved);
    CHECK(values(saved->try_read_rows(0, 4, error)) == expected);
    REQUIRE_FALSE(error);
    check_saved_rows(output, csv::CSVFormat(), expected);
}

TEST_CASE("Document accepts borrowed column names when a scan discovers wider rows") {
    FileGuard input("tests/data/frame-borrowed-names.csv");
    FileGuard output("tests/data/frame-borrowed-names-out.csv");
    write_fixture(input, output.filename + ",id\nAnn,1\nBob,2,extra\n");
    csv::CSVError error;
    csv::CSVFormat format;
    REQUIRE(format.header_row(0).try_delimiter(',', error));
    auto frame = csv::Document::try_create(input.filename, error, format);
    REQUIRE(frame);
    REQUIRE(frame->n_cols() == 2);
    SECTION("Column defaults survive widening") {
        const bool append = GENERATE(false, true);
        if (append) REQUIRE(frame->try_append_column("copy", frame->columns()[0], error));
        else REQUIRE(frame->try_insert_column(1, "copy", frame->columns()[0], error));
        REQUIRE(frame->n_cols() == 4);
        CHECK(frame->try_at(0, error).try_field("copy", error).get_sv() == output.filename);
        REQUIRE_FALSE(error);
    }
    SECTION("Row insertion validates the original values against the wider schema") {
        CHECK_FALSE(frame->try_insert_row(2, frame->columns(), error));
        CHECK(error.code == csv::CSVErrorCode::InvalidArgument);
        CHECK(frame->available_rows() == 2);
        CHECK(frame->n_cols() == 3);
    }
    SECTION("A save destination can be a borrowed name") {
        REQUIRE(frame->try_write(frame->columns()[0], error));
        CHECK(saved_bytes(output) == saved_bytes(input));
    }
    SECTION("Rebasing a renamed column can use another name as the destination") {
        REQUIRE(frame->try_rename_column(1, "code", error));
        auto saved = frame->try_write_and_open(frame->columns()[0], error);
        REQUIRE(saved);
        CHECK(saved_bytes(output) == output.filename + ",code\nAnn,1\nBob,2,extra\n");
    }
}

TEST_CASE("Document rejects invalid ranges and edits without losing rows or columns") {
    FileGuard input("tests/data/document-rejected-edits.csv");
    write_fixture(input, "id,name\n1,Ada\n2,Bob\n");
    csv::CSVError error;
    auto doc = csv::Document::try_create(input.filename, error);
    REQUIRE(doc);
    const auto limit = (std::numeric_limits<size_t>::max)();
    CHECK(doc->try_read_rows(1, limit, error).empty());
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK_FALSE(doc->try_at(limit, error).is_valid());
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK(doc->available_rows() == 0);

    const csv::Document& read_only = *doc;
    auto row = read_only.try_at(0, error);
    REQUIRE_FALSE(error);
    CHECK_FALSE(row.try_erase(error));
    CHECK(error.code == csv::CSVErrorCode::ReadOnlyProxy);
    const auto& view = row;
    CHECK(view.try_field("missing", error).get_sv().empty());
    CHECK(error.code == csv::CSVErrorCode::ColumnNotFound);
    CHECK(view.try_field(2, error).get_sv().empty());
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK(view.try_field("name", error).get_sv() == "Ada");
    REQUIRE_FALSE(error);

    CHECK_FALSE(doc->try_rename_column(1, "", error));
    CHECK(error.code == csv::CSVErrorCode::InvalidArgument);
    CHECK_FALSE(doc->try_append_column("id", error));
    CHECK(error.code == csv::CSVErrorCode::InvalidArgument);
    CHECK(doc->columns() == Fields{"id", "name"});
    REQUIRE(doc->try_erase_column(1, error));
    CHECK_FALSE(doc->try_erase_column(0, error));
    CHECK(error.code == csv::CSVErrorCode::InvalidArgument);
    CHECK(doc->columns() == Fields{"id"});
    CHECK(values(doc->try_read_rows(0, 2, error)) == Values{{"1"}, {"2"}});
    REQUIRE_FALSE(error);
    REQUIRE(doc->try_at(0, error).try_erase(error));
    CHECK(values(doc->try_read_rows(0, 2, error)) == Values{{"2"}});
    CHECK_FALSE(error);
}

#if CSV_EXCEPTIONS_ENABLED
TEST_CASE("Document keeps cell edits attached to reordered rows through export") {
    FileGuard input("tests/data/document-reorder.csv");
    FileGuard output("tests/data/document-reorder-out.csv");
    write_fixture(input, "id,name,tag\n1,A,x\n2,B,y\n3,C,z\n4,D,w\n");
    csv::Document doc(input.filename);
    REQUIRE(doc.advance(2) == 2);
    doc.set_cell(1, 1, "B, edited");
    doc.move_row(1, 3);
    doc.swap_rows(0, 2);
    doc.erase_row(1);
    REQUIRE(doc[1].erase());
    doc.erase_column(2);
    const auto row = doc.at(1);
    CHECK(row[0].get_sv() == "2");
    CHECK(row["name"].get_sv() == "B, edited");
    const Values expected{{"4", "D"}, {"2", "B, edited"}};
    CHECK(values(doc.read_rows(0, 4)) == expected);
    doc.write(output.filename);
    check_saved_rows(output, csv::CSVFormat(), expected);
}

TEST_CASE("Document keeps newly discovered columns when a save observer throws") {
    FileGuard input("tests/data/frame-observer.csv");
    FileGuard output("tests/data/frame-observer-output.csv");
    write_fixture(input, "id,name\n1,A\n2,B,C\n");
    csv::Document frame(input.filename);
    if (GENERATE(false, true)) frame.rename_column(0, "item");
    REQUIRE(frame.n_cols() == 2);
    const auto interrupt = [](csv::SaveStage stage, size_t done, size_t total) {
        if (stage == csv::SaveStage::Indexing && done == total) throw std::runtime_error("interrupted");
    };
    REQUIRE_THROWS_WITH(frame.write_and_open(output.filename, interrupt), "interrupted");
    CHECK_FALSE(std::ifstream(output.filename).good());
    REQUIRE(frame.n_cols() == 3);
    frame.append_column("status", "current");
    const auto saved = frame.write_and_open(output.filename);
    REQUIRE(saved->n_cols() == 4);
    CHECK((*saved)[1][2].get_sv() == "C");
    CHECK((*saved)[1]["status"].get_sv() == "current");
}
#endif

TEST_CASE("Document distinguishes insertion slots from existing row and column positions") {
    FileGuard input("tests/data/document-edit-bounds.csv");
    write_fixture(input, "id,name\n1,Ada\n2,Bob\n");
    csv::CSVError error;
    auto doc = csv::Document::try_create(input.filename, error);
    REQUIRE(doc);
    REQUIRE(doc->try_set_cell(0, 1, "kept", error));
    const auto missing = doc->try_at(2, error);
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK(missing.size() == 0);
    CHECK(missing.try_field("name", error).get_sv().empty());
    CHECK(error.code == csv::CSVErrorCode::ColumnNotFound);

    CHECK_FALSE(doc->try_set_cell(2, 0, "bad row", error));
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK_FALSE(doc->try_set_cell(0, 2, "bad column", error));
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK_FALSE(doc->try_move_row(0, 2, error));
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK_FALSE(doc->try_swap_rows(2, 1, error));
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK_FALSE(doc->try_erase_row(2, error));
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK_FALSE(doc->try_erase_column(2, error));
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK_FALSE(doc->try_rename_column(2, "bad", error));
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK_FALSE(doc->try_insert_column(3, "gap", error));
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);
    CHECK_FALSE(doc->try_insert_row(3, {"3", "gap"}, error));
    CHECK(error.code == csv::CSVErrorCode::IndexOutOfBounds);

    REQUIRE(doc->try_rename_column(1, "name", error));
    REQUIRE_FALSE(error);
    REQUIRE(doc->try_insert_row(2, {"3", "Cam"}, error));
    REQUIRE(doc->try_insert_column(2, "status", "new", error));
    CHECK(doc->columns() == Fields{"id", "name", "status"});
    CHECK(values(doc->try_read_rows(0, 3, error)) == Values{
        {"1", "kept", "new"}, {"2", "Bob", "new"}, {"3", "Cam", "new"}});
    CHECK_FALSE(error);
}

TEST_CASE("Document rejects structural edits that require indexing past an oversized record") {
    FileGuard input("tests/data/document-incomplete.csv");
    FileGuard output("tests/data/document-incomplete-output.csv");
    const size_t window = 512 * 1024;
    write_fixture(input, "id,name\n1,Ada\n2,Bob\n3," + std::string(window, 'x') + "\n4,Cam\n");
    csv::CSVError error;
    csv::CSVFormat format;
    format.header_row(0).threading(false).speculative_parallel_threads(1);
    REQUIRE(format.try_chunk_size(window, error));
    auto doc = csv::Document::try_create(input.filename, error, format);
    REQUIRE(doc);
    CHECK(doc->try_n_rows(error) == 0);
    REQUIRE(error.code == csv::CSVErrorCode::RowTooLarge);
    CHECK_FALSE(doc->try_insert_row(3, {"5", "Eve"}, error));
    CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
    CHECK_FALSE(doc->try_insert_column(0, "first", error));
    CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
    CHECK_FALSE(doc->try_append_column("last", error));
    CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
    CHECK_FALSE(doc->try_erase_column(0, error));
    CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
    CHECK(doc->try_read_rows(0, 4, error).empty());
    CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
    CHECK_FALSE(doc->try_write(output.filename, error));
    CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
    CHECK_FALSE(doc->try_write_and_open(output.filename, error));
    CHECK(error.code == csv::CSVErrorCode::RowTooLarge);
    CHECK_FALSE(std::ifstream(output.filename).good());
    CHECK_FALSE(doc->complete());
    CHECK(doc->available_rows() == 2);
    CHECK(doc->columns() == Fields{"id", "name"});
    CHECK(values(doc->try_read_rows(0, 2, error)) == Values{{"1", "Ada"}, {"2", "Bob"}});
    CHECK_FALSE(error);
}

TEST_CASE("Document cell assignment reports whether the edit was committed after source relocation") {
    FileGuard input("tests/data/document-cell-source.csv");
    FileGuard moved("tests/data/document-cell-moved.csv");
    const bool missing = GENERATE(false, true);
    write_fixture(input, missing ? "id,name\n1,Ada\n2\n" : "id,name\n1,Ada\n2,Bob\n");
    csv::CSVError error;
    auto doc = csv::Document::try_create(input.filename, error);
    REQUIRE(doc);
    REQUIRE(doc->try_n_rows(error) == 2);
    auto row = doc->try_at(1, error);
    auto cell = row.try_field("name", error);
    REQUIRE_FALSE(error);
    // Editing the first record evicts the second from the page cache.
    REQUIRE(doc->try_set_cell(0, 1, "kept", error));
    REQUIRE(std::rename(input.filename.c_str(), moved.filename.c_str()) == 0);
    if (missing) {
        // No original field needs to be read before extending a short row.
        REQUIRE(cell.try_assign("new", error));
        CHECK_FALSE(error);
        CHECK(cell.get_sv() == "new");
    } else {
        CHECK_FALSE(cell.try_assign("new", error));
        CHECK(error.code == csv::CSVErrorCode::ReadFailed);
        CHECK(cell.get_sv() == "Bob");
    }
    CHECK(row.try_field("name", error).get_sv().empty());
    CHECK(error.code == csv::CSVErrorCode::ReadFailed);
    doc->rebind_source(moved.filename);
    CHECK(row.try_field("name", error).get_sv() == (missing ? "new" : "Bob"));
    REQUIRE_FALSE(error);
    REQUIRE(cell.try_assign("revised", error));
    CHECK(cell.get_sv() == "revised");
    CHECK(values(doc->try_read_rows(0, 2, error)) == Values{{"1", "kept"}, {"2", "revised"}});
    CHECK_FALSE(error);
}
