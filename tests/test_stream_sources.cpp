#include "csv.hpp"
#include "shared/non_seekable_stream.hpp"
#include "shared/reader_checks.hpp"

#include <algorithm>
#include <cstdint>
#include <sstream>

#if CSV_EXCEPTIONS_ENABLED
//
// Tests for third-party stream compatibility
// Issue #259: Reader compilation error with some stream sources
//

#include <catch2/catch_all.hpp>
#include <memory>

using namespace csv;

/**
 * Mock stream class that mimics third-party libraries
 * with deleted copy constructors (e.g. boost streams, custom streams)
 */
class NonCopyableStream : public std::istringstream {
public:
    explicit NonCopyableStream(const std::string& data)
        : std::istringstream(data) {}

    // Delete copy constructor and assignment — the point of this mock.
    // Move is intentionally not declared: std::istringstream's move ctor is
    // deleted in some stdlibs (GCC 14), and we never need to move this object.
    NonCopyableStream(const NonCopyableStream&) = delete;
    NonCopyableStream& operator=(const NonCopyableStream&) = delete;
};

TEST_CASE("Third-party stream compatibility", "[stream_sources][issue_259]") {
    
    SECTION("Standard istringstream works") {
        std::istringstream ss("A,B,C\n1,2,3\n4,5,6\n");
        CSVReader reader(ss);
        
        int row_count = 0;
        for (auto& row : reader) {
            REQUIRE(row.size() == 3);
            row_count++;
        }
        REQUIRE(row_count == 2);
    }
    
    SECTION("Non-copyable stream (mimics third-party libraries)") {
        // This stream has a deleted copy constructor
        NonCopyableStream stream("Name,Age,City\nAlice,30,NYC\nBob,25,LA\n");
        
        // Before fix: This would fail compilation with "use of deleted function"
        // After fix: Should work fine because we store stream as reference
        CSVReader reader(stream);
        
        int row_count = 0;
        std::vector<std::string> names;
        for (auto& row : reader) {
            REQUIRE(row.size() == 3);
            names.push_back(row["Name"].get());
            row_count++;
        }
        
        REQUIRE(row_count == 2);
        REQUIRE(names[0] == "Alice");
        REQUIRE(names[1] == "Bob");
    }
    
    SECTION("Non-copyable stream with multiple reads") {
        NonCopyableStream stream("X,Y,Z\n10,20,30\n40,50,60\n70,80,90\n");
        CSVReader reader(stream);
        
        std::vector<int> x_values;
        for (auto& row : reader) {
            x_values.push_back(row["X"].get<int>());
        }
        
        REQUIRE(x_values.size() == 3);
        REQUIRE(x_values[0] == 10);
        REQUIRE(x_values[1] == 40);
        REQUIRE(x_values[2] == 70);
    }
    
    SECTION("Non-copyable stream with custom format") {
        NonCopyableStream stream("Name|Age\nAlice|30\nBob|25\n");
        CSVFormat format;
        format.delimiter('|');
        
        CSVReader reader(stream, format);
        
        int row_count = 0;
        for (auto& row : reader) {
            REQUIRE(row.size() == 2);
            row_count++;
        }
        REQUIRE(row_count == 2);
    }
    
    SECTION("Non-copyable stream passed without explicit copy") {
        // Confirms that CSVReader stores the stream by reference (not by value),
        // so a non-copyable stream can be passed as a named lvalue.
        // Before the fix for issue #259, this would fail to compile because
        // the parser tried to copy the stream object internally.
        NonCopyableStream stream("ID,Value\n1,100\n2,200\n");
        CSVReader reader(stream);

        int row_count = 0;
        for (auto& row : reader) {
            (void)row;
            row_count++;
        }
        REQUIRE(row_count == 2);
    }

    SECTION("Non-seekable stream parses with guessed format") {
        NonSeekableStream stream("A,B,C\n1,2,3\n4,5,6\n");

        // Non-seekable contract: seek/tell must fail.
        stream.seekg(0, std::ios::beg);
        REQUIRE(stream.fail());
        stream.clear();

        REQUIRE(stream.tellg() == std::streampos(-1));
        stream.clear();

        CSVReader reader(stream);

        int row_count = 0;
        for (auto& row : reader) {
            REQUIRE(row.size() == 3);
            REQUIRE(row[0].get<int>() == (row_count * 3 + 1));
            REQUIRE(row[1].get<int>() == (row_count * 3 + 2));
            REQUIRE(row[2].get<int>() == (row_count * 3 + 3));
            row_count++;
        }
        REQUIRE(row_count == 2);
    }

    SECTION("Non-seekable stream parses with custom delimiter") {
        NonSeekableStream stream("X|Y|Z\n10|20|30\n40|50|60\n");
        CSVFormat format;
        format.delimiter('|');

        CSVReader reader(stream, format);

        int row_count = 0;
        for (auto& row : reader) {
            REQUIRE(row.size() == 3);
            REQUIRE(row[0].get<int>() == (row_count == 0 ? 10 : 40));
            REQUIRE(row[1].get<int>() == (row_count == 0 ? 20 : 50));
            REQUIRE(row[2].get<int>() == (row_count == 0 ? 30 : 60));
            row_count++;
        }
        REQUIRE(row_count == 2);
    }

#if CSV_ENABLE_THREADS
    SECTION("Non-seekable stream can use speculative parsing") {
        std::string content = "A,B,C\n";
        size_t expected_rows = 0;
        while (content.size() <= internals::CSV_CHUNK_SIZE_FLOOR + 1024) {
            content += std::to_string(expected_rows);
            content += ",value";
            content += std::to_string(expected_rows);
            content += ",tail\n";
            expected_rows++;
        }

        NonSeekableStream stream(content);
        CSVFormat format;
        format.delimiter(',')
            .chunk_size(internals::CSV_CHUNK_SIZE_FLOOR)
            .speculative_parallel_min_bytes(1)
            .speculative_parallel_threads(2);

        CSVReader reader(stream, format);
        REQUIRE(reader.parse_worker_count() == 2);

        size_t row_count = 0;
        for (auto& row : reader) {
            REQUIRE(row.size() == 3);
            REQUIRE(row["A"].get<size_t>() == row_count);
            REQUIRE(row["B"].get<std::string>() == "value" + internals::to_string(row_count));
            row_count++;
        }

        REQUIRE(row_count == expected_rows);
        REQUIRE(reader.speculative_diagnostics().chunks > 0);
    }
#endif
}

TEST_CASE("StringViewStreamBuf seek coverage", "[stream_sources][string_view_stream]") {
    // StringViewStreamBuf::seekoff and seekpos stay uncovered when tests only do
    // sequential reads via parse_unsafe(). These tests exercise every branch of
    // seekoff/seekpos directly so coverage tools can see them.
    using csv::internals::StringViewStreamBuf;

    const std::string data = "ABCDE";
    StringViewStreamBuf buf(data);
    std::istream stream(&buf);

    SECTION("seekoff beg+0 is start") {
        auto pos = stream.seekg(0, std::ios::beg).tellg();
        REQUIRE(pos == std::streampos(0));
        REQUIRE(stream.get() == 'A');
    }

    SECTION("seekoff cur advances correctly") {
        stream.get(); // consume 'A', current = 1
        stream.seekg(2, std::ios::cur);
        REQUIRE(stream.tellg() == std::streampos(3));
        REQUIRE(stream.get() == 'D');
    }

    SECTION("seekoff end reaches last byte") {
        stream.seekg(-1, std::ios::end);
        REQUIRE(stream.tellg() == std::streampos(4));
        REQUIRE(stream.get() == 'E');
    }

    SECTION("seekoff out-of-range returns failure") {
        // Negative from beg
        auto pos = stream.seekg(-1, std::ios::beg).tellg();
        REQUIRE(pos == std::streampos(-1));
        stream.clear();

        // Past end
        pos = stream.seekg(static_cast<std::streamoff>(data.size() + 1), std::ios::beg).tellg();
        REQUIRE(pos == std::streampos(-1));
        stream.clear();
    }

    SECTION("seekoff with write-only openmode returns failure") {
        // which=out — read buffer should refuse
        auto pos = buf.pubseekoff(0, std::ios::beg, std::ios::out);
        REQUIRE(pos == std::streampos(-1));
    }

    SECTION("seekpos delegates to seekoff correctly") {
        stream.seekg(std::streampos(2));
        REQUIRE(stream.tellg() == std::streampos(2));
        REQUIRE(stream.get() == 'C');
    }

    SECTION("parse_unsafe round-trip is consistent with seek-reset") {
        // Verify that after a seek the remaining parse still yields correct data.
        const std::string csv_data = "X,Y\n10,20\n30,40\n";
        csv::internals::StringViewStreamBuf csv_buf(csv_data);
        std::istream csv_stream(&csv_buf);

        // Advance past the header, then rewind to beg before handing to CSVReader
        csv_stream.get(); // consume 'X'
        csv_stream.seekg(0, std::ios::beg);
        REQUIRE(csv_stream.tellg() == std::streampos(0));

        CSVReader reader(csv_stream);
        std::vector<int> xs, ys;
        for (auto& row : reader) {
            xs.push_back(row["X"].get<int>());
            ys.push_back(row["Y"].get<int>());
        }

        REQUIRE(xs == std::vector<int>{10, 30});
        REQUIRE(ys == std::vector<int>{20, 40});
    }
}
#endif

#include "shared/explicit_error_helpers.hpp"

using namespace csv;

namespace {
    // A full read succeeds. Probing for the end of that exact-size
    // window is the first operation that discovers the stream failure.
    class FailingEndProbe : public std::stringbuf {
    public:
        explicit FailingEndProbe(const std::string& text)
            : std::stringbuf(text, std::ios::in), input(this) {}

        std::istream input;

    private:
        int_type underflow() override {
            input.setstate(std::ios::badbit);
            return traits_type::eof();
        }
    };

#if CSV_EXCEPTIONS_ENABLED
    class FailingReadBuffer : public std::streambuf {
        std::streamsize xsgetn(char*, std::streamsize) override {
            throw std::ios_base::failure("read failed");
        }
    };
#endif
}

TEST_CASE("Checked stream reads distinguish throwing EOF from hard errors", "[explicit_errors]") {
    CSVError error;
    CSVFormat format;
    format.header_row(0).threading(false);
    REQUIRE(format.try_delimiter(',', error));
    REQUIRE(format.try_chunk_size(internals::CSV_CHUNK_SIZE_FLOOR, error));
    SECTION("A failure after the preview takes priority over EOF") {
        std::istringstream input("id,note\n1," + std::string(internals::CSV_HEAD_PREVIEW_SIZE, 'x'));
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        input.setstate(std::ios::eofbit | std::ios::badbit);
        CSVRow row;
        CHECK_FALSE(reader->try_read_row(row, error));
        CHECK(error.code == CSVErrorCode::ReadFailed);
    }
    SECTION("A failed EOF probe takes priority over the row size limit") {
        FailingEndProbe source("id,note\n1," + std::string(format.get_chunk_size() - 2, 'x'));
        auto reader = CSVReader::try_open(source.input, error, format);
        REQUIRE(reader);
        CSVRow row;
        CHECK_FALSE(reader->try_read_row(row, error));
        CHECK(source.input.bad());
        CHECK(error.code == CSVErrorCode::ReadFailed);
    }
    SECTION("EOF exception mask") {
        std::istringstream input("a,b\n3,7\n");
        input.exceptions(std::ios::failbit | std::ios::badbit);
        auto reader = CSVReader::try_open(input, error);
#if CSV_EXCEPTIONS_ENABLED
        REQUIRE(reader);
        CSVRow row;
        REQUIRE(reader->try_read_row(row, error));
        REQUIRE(row.try_field("b", error).get_sv() == "7");
        REQUIRE_FALSE(reader->try_read_row(row, error));
        REQUIRE_FALSE(error);
#else
        REQUIRE_FALSE(reader);
        REQUIRE(error.code == CSVErrorCode::InvalidArgument);
#endif
        REQUIRE(input.exceptions() == (std::ios::failbit | std::ios::badbit));
    }
#if CSV_EXCEPTIONS_ENABLED
    SECTION("Initial read failure") {
        FailingReadBuffer buffer;
        std::istream input(&buffer);
        input.exceptions(std::ios::badbit);
        REQUIRE_FALSE(CSVReader::try_open(input, error));
        REQUIRE(error.code == CSVErrorCode::ReadFailed);
        REQUIRE(input.exceptions() == std::ios::badbit);
    }
    SECTION("Owned stream constructor uses the same initialization") {
        std::unique_ptr<std::istream> input(new std::istringstream("a,b\n3,7\n"));
        CSVReader reader(std::move(input));
        CSVRow row;
        REQUIRE(reader.read_row(row));
        REQUIRE(row["b"].get<int>() == 7);
    }
#endif
}

namespace {
    class CountedPreviewBuffer : public NonSeekableStringBuf {
    public:
        using NonSeekableStringBuf::NonSeekableStringBuf;

        struct Read {
            size_t source_offset;
            size_t requested;
            size_t received;
            std::uintptr_t destination;
        };

        size_t bytes_read() const noexcept { return bytes_read_; }
        const std::vector<Read>& reads() const noexcept { return reads_; }

    protected:
        std::streamsize xsgetn(char* destination, std::streamsize size) override {
            const auto read = NonSeekableStringBuf::xsgetn(destination, size);
            reads_.push_back({bytes_read_, static_cast<size_t>(size), static_cast<size_t>(read),
                reinterpret_cast<std::uintptr_t>(destination)});
            bytes_read_ += static_cast<size_t>(read);
            return read;
        }

    private:
        size_t bytes_read_ = 0;
        std::vector<Read> reads_;
    };

    class SourceBudgetReader : public CSVReader {
    public:
        explicit SourceBudgetReader(CSVReader&& reader) : CSVReader(std::move(reader)) {}

        using CSVReader::read_csv;

        size_t buffered_rows() const { return records->size(); }
        bool has_background_queue() const { return records->shared() != nullptr; }
    };
}

TEST_CASE("Complete single-worker previews keep ordinary and bound reads local",
    "[reader_queue][stream_sources]") {
    // A partial preview still needs background handoff with one worker.
    const bool complete = GENERATE(false, true);
    const int mode = GENERATE(0, 1, 2);
    CSVError error;
    CSVFormat format;
    REQUIRE(format.try_delimiter(',', error));
    format.header_row(0).threading(mode != 0)
        .speculative_parallel_threads(mode == 2 ? 2 : 1).speculative_parallel_min_bytes(0);
    REQUIRE(format.try_chunk_size(internals::CSV_CHUNK_SIZE_FLOOR, error));

    const size_t row_count = complete ? 100 : 500001;
    std::string data = "id,value\n";
    for (size_t i = 0; i + 1 < row_count; ++i)
        data += std::to_string(i) + ",long-ordinary-field\n";
    data += std::to_string(row_count - 1) + ",last";

    auto validate = [&](CSVReader& initial) {
        SourceBudgetReader reader(std::move(initial));
        const bool background = format.is_threading_enabled() && (!complete || mode == 2);
        CHECK(reader.has_background_queue() == background);
        CHECK(reader.get_format().is_threading_enabled() == format.is_threading_enabled());
        CHECK(reader.parse_worker_count() == (CSV_ENABLE_THREADS && mode == 2 ? 2u : 1u));
        // Start with a binding before any ordinary row can be buffered.
        // Switching to lookahead must resume at the next record.
        int first = -1;
        auto first_binding = reader.try_bind_columns(error, column(0, first));
        REQUIRE_FALSE(error);
        REQUIRE(reader.try_read_row(first_binding, error));
        CHECK(first == 0);
        REQUIRE(reader.try_has_next_row(error));
        REQUIRE(reader.try_has_next_row(error));
        CSVRow retained;
        REQUIRE(reader.try_read_row(retained, error));
        int id = -1;
        std::string value;
        auto binding = reader.try_bind_columns(error, id, value);
        REQUIRE_FALSE(error);
        REQUIRE(reader.try_read_row(binding, error));
        CHECK(id == 2);
        CHECK(value == "long-ordinary-field");
        std::vector<CSVRow> rows;
        size_t next = 3;
        while (reader.try_read_chunk(rows, 4093, error)) {
            for (const auto& row : rows) {
                size_t actual = 0;
                if (!row.try_field(0, error).try_get(actual) || actual != next) {
                    CAPTURE(next, actual);
                    FAIL("Queue refill skipped or repeated a row");
                }
                ++next;
            }
        }
        REQUIRE_FALSE(error);
        CHECK(next == row_count);
        CHECK(retained.try_field(0, error).get_sv() == "1");
        CHECK_FALSE(reader.try_has_next_row(error));
        CHECK_FALSE(error);
        CHECK((reader.speculative_diagnostics().chunks > 0) == (CSV_ENABLE_THREADS && mode == 2 && !complete));
    };
#if !defined(__EMSCRIPTEN__)
    SECTION("Memory-mapped file") {
        FileGuard file("tests/data/fake_data/reader_queue.csv");
        {
            std::ofstream out(file.filename, std::ios::binary);
            REQUIRE(out << data);
        }
        auto reader = CSVReader::try_open(file.filename, error, format);
        REQUIRE(reader);
        validate(*reader);
    }
#endif
    SECTION("Stream") {
        std::istringstream input(data);
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        validate(*reader);
    }
}

TEST_CASE("A preview exactly at the byte limit preserves the unterminated final row",
    "[stream_sources][preview]") {
    const std::string prefix = "id,note\n17,first\n23,";
    const std::string tail(internals::CSV_HEAD_PREVIEW_SIZE - prefix.size(), 'x');
    const std::string content = prefix + tail;
    CSVError error;
    CSVFormat format;
    REQUIRE(format.try_delimiter(',', error));
    format.header_row(0).speculative_parallel_threads(1);

    auto validate = [&](CSVReader& initial, bool complete) {
        SourceBudgetReader reader(std::move(initial));
        CHECK(reader.has_background_queue() == (format.is_threading_enabled() && !complete));
        int id = 0;
        csv::string_view note;
        auto binding = reader.try_bind_columns(error, id, note);
        REQUIRE_FALSE(error);
        REQUIRE(reader.try_read_row(binding, error));
        CHECK(id == 17);
        CHECK(note == "first");
        REQUIRE(reader.try_read_row(binding, error));
        CHECK(id == 23);
        CHECK(note == csv::string_view(tail));
        CHECK_FALSE(reader.try_read_row(binding, error));
        CHECK_FALSE(error);
    };

#if !defined(__EMSCRIPTEN__)
    SECTION("Filename size establishes EOF at open") {
        FileGuard file("tests/data/fake_data/exact_preview.csv");
        {
            std::ofstream out(file.filename, std::ios::binary);
            REQUIRE(out << content);
        }
        auto reader = CSVReader::try_open(file.filename, error, format);
        REQUIRE(reader);
        validate(*reader, true);
    }
#endif
    SECTION("A borrowed stream can signal EOF between preview and refill") {
        const bool peek = GENERATE(false, true);
        NonSeekableStream input(content);
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        // Filling the preview exactly must not probe a potentially live source.
        REQUIRE_FALSE(input.eof());
        if (peek) REQUIRE(input.peek() == std::char_traits<char>::eof());
        validate(*reader, false);
        CHECK(input.eof());
    }
}

TEST_CASE("Stream startup reuses the preview and preserves its unread rows", "[stream_sources][preview]") {
    const bool has_header = GENERATE(false, true);
    const bool threaded = GENERATE(false, true);
    const size_t chunk_size = GENERATE(internals::CSV_CHUNK_SIZE_FLOOR, internals::CSV_CHUNK_SIZE_DEFAULT);
    CSVError error;
    CSVFormat format;
    REQUIRE(format.try_delimiter(',', error));
    format.threading(threaded).speculative_parallel_threads(2);
    REQUIRE(format.try_chunk_size(chunk_size, error));
    if (has_header) format.header_row(0);
    else format.no_header();

    const std::string note = "before\n" + std::string(internals::CSV_HEAD_PREVIEW_SIZE, 'x') + "\nafter";
    std::string content = "\xef\xbb\xbf";
    if (has_header) content += "id,note\r\n";
    const size_t first_offset = content.size();
    content += "17,preview-start\r\n23,\"" + note + "\"\r\n";
    const size_t last_offset = content.size();
    content += "39,at-eof";

    const auto validate = [&](CSVReader& initial) {
        SourceBudgetReader reader(std::move(initial));
        CHECK(reader.utf8_bom());
        if (has_header) {
            CHECK(reader.get_col_names() == std::vector<std::string>{"id", "note"});
        } else {
            CHECK(reader.get_col_names().empty());
        }

        CSVRow row;
        REQUIRE(reader.try_read_row(row, error));
        CHECK(row.byte_offset() == first_offset);
        CHECK(row.try_field(0, error).get_sv() == "17");
        CHECK(row.try_field(1, error).get_sv() == "preview-start");

        // A small protected read may leave this record pending. Only the
        // configured budget can determine whether it is too large.
        REQUIRE(reader.read_csv(32));
        int id = 0;
        std::string bound_note;
        auto bound = reader.try_bind_columns(error, id, bound_note);
        REQUIRE_FALSE(error);
        REQUIRE(reader.try_read_row(bound, error));
        CHECK(id == 23);
        CHECK(bound_note == note);

        REQUIRE(reader.try_read_row(row, error));
        CHECK(row.byte_offset() == last_offset);
        CHECK(row.try_field(0, error).get_sv() == "39");
        CHECK(row.try_field(1, error).get_sv() == "at-eof");
        CHECK_FALSE(reader.try_read_row(row, error));
        CHECK_FALSE(error);
    };

#if !defined(__EMSCRIPTEN__)
    SECTION("Memory-mapped file") {
        FileGuard file("tests/data/fake_data/startup_preview.csv");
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
        CountedPreviewBuffer buffer(content);
        std::istream input(&buffer);
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        // Opening used to fill the entire first source window synchronously.
        REQUIRE(buffer.bytes_read() == internals::CSV_HEAD_PREVIEW_SIZE);
        validate(*reader);
    }
}

TEST_CASE("Header resolution can read beyond the preview", "[stream_sources][preview]") {
    const bool preview_ends_in_header = GENERATE(false, true);
    const std::string multiline = "line one\n" + std::string(internals::CSV_HEAD_PREVIEW_SIZE, 'x') + "\nline two";
    const std::string id_name = preview_ends_in_header ? multiline : "id";
    std::string content = "\xef\xbb\xbf\"" + multiline + "\"";
    if (!preview_ends_in_header) content += "\r\nid";
    content += ",quantity\r\n11,28\r\n";
    const size_t last_offset = content.size();
    content += "12,35";

    CSVError error;
    CSVFormat format;
    REQUIRE(format.try_delimiter(',', error));
    format.header_row(preview_ends_in_header ? 0 : 1).threading(false);
    REQUIRE(format.try_chunk_size(internals::CSV_CHUNK_SIZE_FLOOR, error));
    const auto validate = [&](CSVReader& reader) {
        CHECK(reader.utf8_bom());
        REQUIRE(reader.get_col_names() == std::vector<std::string>{id_name, "quantity"});
        int id = 0;
        int quantity = 0;
        auto bound = reader.try_bind_columns(error, column(id_name, id), column("quantity", quantity));
        REQUIRE_FALSE(error);
        REQUIRE(reader.try_read_row(bound, error));
        CHECK(id == 11);
        CHECK(quantity == 28);

        CSVRow row;
        REQUIRE(reader.try_read_row(row, error));
        CHECK(row.byte_offset() == last_offset);
        CHECK(row.try_field(0, error).get_sv() == "12");
        CHECK(row.try_field(1, error).get_sv() == "35");
        CHECK_FALSE(reader.try_read_row(row, error));
        CHECK_FALSE(error);
    };

#if !defined(__EMSCRIPTEN__)
    SECTION("Memory-mapped file") {
        FileGuard file("tests/data/fake_data/startup_header.csv");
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

TEST_CASE("Automatic CSVRow windows leave space for escapes and retry long records", "[source_budget]") {
    // The normal input window can shrink without changing which records fit.
    const size_t budget = internals::CSV_CHUNK_SIZE_DEFAULT;
    const bool fixed = GENERATE(false, true);
    CSVError error;
    CSVFormat format;
    REQUIRE(format.try_delimiter(',', error));
    format.header_row(0).threading(false);
    if (fixed) REQUIRE(format.try_chunk_size(budget, error));

    const std::string header = "id,note\n";
    // Force the first data record past the header preview on both backends.
    const std::string first = std::string(internals::CSV_HEAD_PREVIEW_SIZE, '1') + ",\"a\"\"b\"\n";
    const std::string large = "2,\"" + std::string(budget / 2, 'x') + "\"\"y\"";
    const auto content = header + first + large + "\n3,end\n";
    const auto validate = [&](CSVReader& initial, const CountedPreviewBuffer* stream, bool fits) {
        SourceBudgetReader reader(std::move(initial));
        REQUIRE(reader.get_format().get_chunk_size() == budget);
        CSVRow early;
        REQUIRE(reader.try_read_row(early, error));
        const auto borrowed = early.try_field(1, error).get_sv();
        REQUIRE(borrowed == "a\"b");
        if (stream) CHECK(stream->bytes_read() == (fixed ? content.size() : header.size() + budget / 2));
        // A known file that fits should not require a second window.
        if (!stream) CHECK(reader.buffered_rows() == ((fits || fixed) ? 2u : 0u));

        std::vector<CSVRow> rows;
        REQUIRE(reader.try_read_chunk(rows, 2, error));
        REQUIRE_FALSE(error);
        REQUIRE(rows.size() == 2);
        CHECK(rows[0].byte_offset() == header.size() + first.size());
        CHECK(rows[0].raw_length() == large.size());
        const auto note = rows[0].try_field(1, error).get_sv();
        REQUIRE(note.size() == budget / 2 + 2);
        CHECK(note.substr(note.size() - 3) == "x\"y");
        CHECK(rows[1].raw_length() == sizeof("3,end") - 1);
        CHECK(borrowed == "a\"b");
        if (!fits) {
            CSVRow tail;
            REQUIRE(reader.try_read_row(tail, error));
            CHECK(tail.try_field(1, error).get_sv().size() == budget / 2);
        }
        CHECK_FALSE(reader.try_has_next_row(error));
        CHECK_FALSE(error);
    };

#if !defined(__EMSCRIPTEN__)
    SECTION("Memory-mapped file") {
        const bool fits = GENERATE(false, true);
        FileGuard file("tests/data/fake_data/automatic_row_window.csv");
        {
            std::ofstream out(file.filename, std::ios::binary);
            REQUIRE(out << content);
            if (!fits) REQUIRE(out << "4," << std::string(budget / 2, 't') << '\n');
        }
        auto reader = CSVReader::try_open(file.filename, error, format);
        REQUIRE(reader);
        validate(*reader, nullptr, fits);
    }
#endif
    SECTION("Non-seekable stream") {
        CountedPreviewBuffer buffer(content);
        std::istream input(&buffer);
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        validate(*reader, &buffer, true);
    }
}

TEST_CASE("Reader source windows stay within one chunk budget", "[source_budget][speculative]") {
    const size_t fixed_budget = GENERATE(size_t(0), internals::CSV_CHUNK_SIZE_FLOOR + 3,
        internals::CSV_CHUNK_SIZE_DEFAULT);
    CSVError error;
    CSVFormat format;
    format.header_row(0).speculative_parallel_threads(2).speculative_parallel_min_bytes(1);
    if (fixed_budget != 0) REQUIRE(format.try_chunk_size(fixed_budget, error));
    const size_t workers = format.is_threading_enabled() ? 2 : 1;
    const size_t budget = fixed_budget != 0 ? fixed_budget : workers * internals::CSV_CHUNK_SIZE_DEFAULT;
    const size_t row_count = 500000;
    const size_t first_id = 1000000;
    const std::string note = "abcdefghijklmnopqrstuvwxyz0123456789";
    const size_t row_bytes = 7 + note.size() + 2;
    const std::string header = "id,note\n";
    // Streams refill after the header. Files first consume the preview.
    // Keep both split rows the same width so the offset checks still apply.
    const size_t stream_split = budget / row_bytes;
    const size_t file_split = stream_split + (internals::CSV_HEAD_PREVIEW_SIZE - header.size()) / row_bytes;
    const std::string multiline = "\"first\n\"\"quoted\"\" line, second line\"";
    REQUIRE(multiline.size() == note.size());
    REQUIRE(budget % row_bytes > sizeof("1000000,\"") - 1);
    REQUIRE(budget % row_bytes < row_bytes - 1);
    std::string content = header;
    content.reserve(header.size() + row_count * row_bytes);
    for (size_t i = 0; i + 1 < row_count; ++i) {
        const auto& field = i == stream_split || i == file_split ? multiline : note;
        content += std::to_string(first_id + i) + ',' + field + '\n';
    }

    content += std::to_string(first_id + row_count - 1) + ",\"last\n\"\"record\"\"\"";

    const auto validate = [&](CSVReader& initial, const CountedPreviewBuffer* stream) {
        // A default allocation must scale, while an explicitly selected 10 MB
        // allocation remains fixed even though it equals the per-worker default.
        CHECK(initial.get_format().get_chunk_size() == budget);
        SourceBudgetReader reader(std::move(initial));
        const size_t rows_per_window = budget / row_bytes;
        const size_t split = stream ? stream_split : file_split;
        bool saw_split = false;
        size_t consumed = 0;
        size_t independent_reads = 0;
        bool saw_full_window = false;
        CSVRow retained;
        std::vector<CSVRow> rows;
        while (consumed < row_count) {
            // The protected entry point is available to derived readers. A
            // caller-supplied byte count must still respect the reader budget.
            REQUIRE(reader.read_csv(2 * budget));
            const size_t buffered = reader.buffered_rows();
            REQUIRE(buffered > 0);
            REQUIRE(buffered <= rows_per_window);
            saw_full_window = saw_full_window || buffered == rows_per_window;
            const size_t position = stream ? stream->bytes_read() : 0;
            REQUIRE(reader.read_csv(2 * budget));
            CHECK(reader.buffered_rows() == buffered);
            if (stream) CHECK(stream->bytes_read() == position);

            REQUIRE(reader.try_read_chunk(rows, buffered, error));
            REQUIRE(rows.size() == buffered);
            if (consumed == 0) retained = rows.front();
            if (consumed == split) {
                CHECK(rows.front().try_field(1, error).get_sv() == "first\n\"quoted\" line, second line");
                saw_split = true;
            }
            for (const auto& row : rows) {
                size_t id = 0;
                if (!row.try_field(0, error).try_get(id) || id != first_id + consumed ||
                    row.byte_offset() != header.size() + consumed * row_bytes) {
                    CAPTURE(id, consumed, row.byte_offset());
                    FAIL("Source reads must preserve the order and offsets of buffered records");
                }
                ++consumed;
            }

            if (stream) {
                const auto id = rows.back().try_field(0, error).get_sv();
                const size_t offset = rows.back().byte_offset();
                const auto& read = stream->reads().back();
                if (offset >= read.source_offset && offset + rows.back().raw_length() <= read.source_offset + read.received) {
                    // A retained field must be independent of the stream buffer.
                    const auto address = reinterpret_cast<std::uintptr_t>(id.data());
                    CHECK_FALSE((address >= read.destination && address < read.destination + read.received));
                    ++independent_reads;
                }
            }
        }
        CHECK(consumed == row_count);
        CHECK(rows.back().try_field(1, error).get_sv() == "last\n\"record\"");
        CHECK(saw_full_window);
        CHECK(saw_split);
        CHECK(retained.byte_offset() == header.size());
        CHECK(retained.try_field(0, error).get_sv() == "1000000");
        CHECK(retained.try_field(1, error).get_sv() == note);
        CHECK_FALSE(reader.try_has_next_row(error));
        REQUIRE_FALSE(error);
        if (stream) {
            CHECK(stream->bytes_read() == content.size());
            CHECK(independent_reads > 1);
            for (const auto& read : stream->reads()) CHECK(read.requested <= budget);
        }
#if CSV_ENABLE_THREADS
        const auto chunks = reader.speculative_diagnostics().chunks;
        CHECK(chunks > 0);
        // Two workers split one automatic 20 MB window into four slices
        // or two fixed 10 MB windows into two slices each. Both paths
        // finish the remaining 2 to 2.5 MB and unterminated row locally.
        if (budget >= internals::CSV_CHUNK_SIZE_DEFAULT) CHECK(chunks == 4);
#endif
    };

#if !defined(__EMSCRIPTEN__)
    SECTION("Memory-mapped file") {
        FileGuard file("tests/data/fake_data/source_budget.csv");
        {
            std::ofstream out(file.filename, std::ios::binary);
            REQUIRE(out << content);
        }
        auto reader = CSVReader::try_open(file.filename, error, format);
        REQUIRE(reader);
        validate(*reader, nullptr);
    }
#endif
    SECTION("Non-seekable stream") {
        CountedPreviewBuffer buffer(content);
        std::istream input(&buffer);
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        validate(*reader, &buffer);
    }
}

TEST_CASE("Reopening a reader resolves automatic input budgets again", "[source_budget]") {
    const size_t worker_budget = internals::CSV_CHUNK_SIZE_DEFAULT;
    const std::string content = "id,note\n7,seven\n";
    CSVFormat format;
    CSVError error;
    REQUIRE(format.try_delimiter(',', error));
    format.header_row(0).speculative_parallel_threads(2).speculative_parallel_min_bytes(1);

    const auto validate = [&](const auto& resolve) {
        // Rejecting an invalid budget must leave the automatic setting intact.
        REQUIRE_FALSE(format.try_chunk_size(1, error));
        REQUIRE(error.code == CSVErrorCode::InvalidChunkSize);
        auto automatic = resolve(format);
        const size_t workers = format.is_threading_enabled() ? 2 : 1;
        CHECK(automatic.get_chunk_size() == workers * worker_budget);

        // Both the file and the exhausted stream preview have a known size.
        automatic.speculative_parallel_threads(3).speculative_parallel_min_bytes(content.size() + 1);
        CHECK(resolve(automatic).get_chunk_size() == worker_budget);
        automatic.speculative_parallel_min_bytes(content.size());
        CHECK(resolve(automatic).get_chunk_size() == (format.is_threading_enabled() ? 3 : 1) * worker_budget);
        automatic.threading(false);
        CHECK(resolve(automatic).get_chunk_size() == worker_budget);

        // A throwing configure call should set a fixed budget just like its
        // checked counterpart, even when given the default per-worker value.
#if CSV_EXCEPTIONS_ENABLED
        format.chunk_size(worker_budget);
#else
        REQUIRE(format.try_chunk_size(worker_budget, error));
#endif
        REQUIRE_FALSE(format.try_chunk_size(1, error));
        REQUIRE(error.code == CSVErrorCode::InvalidChunkSize);
        auto fixed = resolve(format);
        CHECK(fixed.get_chunk_size() == worker_budget);
        fixed.speculative_parallel_threads(3);
        CHECK(resolve(fixed).get_chunk_size() == worker_budget);
    };

#if !defined(__EMSCRIPTEN__)
    SECTION("Memory-mapped file") {
        FileGuard file("tests/data/fake_data/resolved_source_budget.csv");
        {
            std::ofstream out(file.filename, std::ios::binary);
            REQUIRE(out << content);
        }
        validate([&](const CSVFormat& settings) {
            auto reader = CSVReader::try_open(file.filename, error, settings);
            REQUIRE(reader);
            return reader->get_format();
        });
    }
#endif
    SECTION("Stream") {
        validate([&](const CSVFormat& settings) {
            std::istringstream input(content);
            auto reader = CSVReader::try_open(input, error, settings);
            REQUIRE(reader);
            return reader->get_format();
        });
    }
}

#if CSV_ENABLE_THREADS
TEST_CASE("An unknown stream reads a serial window before it reaches the speculation threshold",
    "[stream_sources][source_budget]") {
    const size_t serial_budget = internals::CSV_CHUNK_SIZE_DEFAULT;
    const std::string header = "id,note\n";
    const std::string record = "123,abcdefghijklmnopqrstuvwxyz0123456789\n";
    std::string content = header;
    content.reserve(header.size() + 500000 * record.size());
    for (size_t i = 0; i < 500000; ++i) content += record;

    CSVError error;
    CSVFormat format;
    REQUIRE(format.try_delimiter(',', error));
    format.header_row(0).speculative_parallel_threads(4).speculative_parallel_min_bytes(3 * serial_budget);
    CountedPreviewBuffer buffer(std::move(content));
    std::istream input(&buffer);
    auto reader = CSVReader::try_open(input, error, format);
    REQUIRE(reader);
    CHECK(reader->parse_worker_count() == 4);
    REQUIRE(buffer.bytes_read() == internals::CSV_HEAD_PREVIEW_SIZE);

    // Reading a row must not wait for the full prospective parallel budget
    // while the source extent is still below the speculation threshold.
    CSVRow row;
    REQUIRE(reader->try_read_row(row, error));
    CHECK(row.try_field(0, error).get_sv() == "123");
    CHECK(row.try_field(1, error).get_sv() == "abcdefghijklmnopqrstuvwxyz0123456789");
    REQUIRE(buffer.reads().size() == 2);
    CHECK(buffer.bytes_read() == header.size() + serial_budget);
    csv_test::check_reader_path(*reader, 4, csv_test::ParsePath::Local);
}

TEST_CASE("Automatic input budgets can hold a record larger than a serial window",
    "[stream_sources][source_budget]") {
    const size_t serial_budget = internals::CSV_CHUNK_SIZE_DEFAULT;
    const size_t threshold = serial_budget + serial_budget / 2;
    const std::string note(threshold + 17, 'x');
    const std::string header = "id,note\n";
    // The oversized record ends at EOF without a trailing newline.
    const std::string content = header + "123,\"" + note + "\"";
    CSVError error;
    CSVFormat format;
    REQUIRE(format.try_delimiter(',', error));
    format.header_row(0).speculative_parallel_threads(2).speculative_parallel_min_bytes(threshold);

    const auto validate = [&](CSVReader& reader) {
        CSVRow row;
        REQUIRE(reader.try_read_row(row, error));
        CHECK(row.byte_offset() == header.size());
        CHECK(row.try_field(0, error).get_sv() == "123");
        const auto field = row.try_field(1, error).get_sv();
        REQUIRE(field.size() == note.size());
        CHECK(std::equal(field.begin(), field.end(), note.begin()));
        CHECK_FALSE(reader.try_read_row(row, error));
        REQUIRE_FALSE(error);
        // The retry reached the threshold even for the seekless source.
        csv_test::check_reader_path(reader, 2, csv_test::ParsePath::Speculative);
    };

#if !defined(__EMSCRIPTEN__)
    SECTION("Memory-mapped file") {
        FileGuard file("tests/data/fake_data/grown_source_budget.csv");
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
        CountedPreviewBuffer buffer(content);
        std::istream input(&buffer);
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        validate(*reader);
        REQUIRE(buffer.reads().size() >= 3);
        CHECK(buffer.reads()[1].source_offset + buffer.reads()[1].requested == header.size() + serial_budget);
        CHECK(buffer.bytes_read() == content.size());
    }
}

TEST_CASE("Draining buffered rows leaves the next source window unread", "[source_budget]") {
    const bool chunk_first = GENERATE(false, true);
    constexpr size_t row_count = 500001;
    constexpr size_t first_id = 1000000;
    const std::string header = "id,note\n";
    const std::string note = "distinct value across windows";
    const size_t row_bytes = 7 + note.size() + 2;
    std::string content = header;
    content.reserve(header.size() + row_count * row_bytes);
    for (size_t i = 0; i < row_count; ++i) {
        content += std::to_string(first_id + i) + ',' + note + '\n';
    }
    content.pop_back();
    // The second budget ends exactly at an unterminated record on streams.
    const size_t budget = GENERATE_COPY(internals::CSV_CHUNK_SIZE_DEFAULT, content.size() - header.size());

    CSVError error;
    CSVFormat format;
    format.header_row(0)
        .speculative_parallel_threads(4).speculative_parallel_min_bytes(1);
    REQUIRE(format.try_chunk_size(budget, error));

    const auto validate = [&](CSVReader& initial, const CountedPreviewBuffer* stream) {
        size_t consumed = 0;
        const auto check_row = [&](const CSVRow& row) {
            size_t id = 0;
            if (row.byte_offset() != header.size() + consumed * row_bytes
                || !row.try_field(0, error).try_get(id) || id != first_id + consumed
                || row.try_field(1, error).get_sv() != note) {
                CAPTURE(id, consumed, row.byte_offset());
                FAIL("Source reads must preserve row contents, order, and offsets");
            }
            ++consumed;
        };
        CSVRow row;
        const size_t preview_rows = (internals::CSV_HEAD_PREVIEW_SIZE - header.size()) / row_bytes;
        for (size_t i = 0; i < preview_rows; ++i) {
            if (!initial.try_read_row(row, error)) {
                CAPTURE(i, error.message());
                FAIL("Preview rows must be readable");
            }
            check_row(row);
        }

        // A peek drives demand beyond the preview without detaching its output.
        REQUIRE(initial.try_has_next_row(error));
        SourceBudgetReader reader(std::move(initial));
        const size_t demand_rows = reader.buffered_rows();
        const size_t demand_chunks = reader.speculative_diagnostics().chunks;
        REQUIRE(demand_rows > 1);
        REQUIRE(demand_chunks > 0);
        const size_t source_reads = stream ? stream->reads().size() : 0;
        if (stream) CHECK(stream->bytes_read() == header.size() + budget);

        std::vector<CSVRow> batch;
        if (chunk_first) {
            REQUIRE(reader.try_read_chunk(batch, demand_rows, error));
            for (const auto& value : batch) check_row(value);
        } else {
            for (size_t i = 0; i < demand_rows; ++i) {
                if (!reader.try_read_row(row, error)) {
                    CAPTURE(i, error.message());
                    FAIL("Every buffered record must remain readable");
                }
                check_row(row);
            }
        }
        REQUIRE(consumed == preview_rows + demand_rows);

        // Moving joins any scheduled worker, so the observation has no
        // dependence on how quickly that worker runs.
        SourceBudgetReader joined(std::move(reader));
        CHECK(joined.speculative_diagnostics().chunks == demand_chunks);
        CHECK(joined.buffered_rows() == 0);
        if (stream) CHECK(stream->reads().size() == source_reads);

        if (joined.try_has_next_row(error)) {
            REQUIRE(joined.try_read_row(row, error));
            check_row(row);
        }
        REQUIRE_FALSE(error);
        while (joined.try_read_chunk(batch, 4096, error))
            for (const auto& value : batch) check_row(value);
        CHECK_FALSE(error);
        CHECK(consumed == row_count);
        CHECK(joined.n_rows() == row_count);
        CHECK_FALSE(joined.try_has_next_row(error));
        CHECK_FALSE(error);
        if (stream) CHECK(stream->bytes_read() == content.size());
    };

#if !defined(__EMSCRIPTEN__)
    SECTION("Memory-mapped file") {
        FileGuard file("tests/data/fake_data/drain_buffered_rows.csv");
        {
            std::ofstream out(file.filename, std::ios::binary);
            REQUIRE(out << content);
        }
        auto reader = CSVReader::try_open(file.filename, error, format);
        REQUIRE(reader);
        validate(*reader, nullptr);
    }
#endif
    SECTION("Non-seekable stream") {
        CountedPreviewBuffer buffer(content);
        std::istream input(&buffer);
        auto reader = CSVReader::try_open(input, error, format);
        REQUIRE(reader);
        validate(*reader, &buffer);
    }
}
#endif
