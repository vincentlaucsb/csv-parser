#include "csv_indexed.hpp"
#include "csv_document.hpp"

#include <internal/data_frame/row_storage.hpp>
#include <internal/parser/core.hpp>

#include <algorithm>
#include <cstdio>
#include <limits>
#include <map>
#include <mutex>
#include <utility>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

namespace csv {
    namespace {
        constexpr size_t page_records = 500;
        constexpr size_t progress_records = 4096;
        constexpr size_t page_bytes = 1024 * 1024;
        constexpr size_t inserted_tag = size_t(1) << (std::numeric_limits<size_t>::digits - 1);

        using File = std::unique_ptr<std::FILE, decltype(&std::fclose)>;

#if defined(_WIN32)
        File open_windows_file(const std::string& path, DWORD access, DWORD sharing,
            DWORD disposition, int descriptor_flags, const char* mode) {
            const auto handle = CreateFileA(path.c_str(), access, sharing,
                nullptr, disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle == INVALID_HANDLE_VALUE) return File(nullptr, std::fclose);
            const int descriptor = _open_osfhandle(reinterpret_cast<intptr_t>(handle),
                descriptor_flags | _O_BINARY);
            if (descriptor == -1) {
                CloseHandle(handle);
                return File(nullptr, std::fclose);
            }
            std::FILE* file = _fdopen(descriptor, mode);
            if (!file) _close(descriptor);
            return File(file, std::fclose);
        }
#endif

        File open_source(const std::string& path) {
#if defined(_WIN32)
            return open_windows_file(path, GENERIC_READ,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                OPEN_EXISTING, _O_RDONLY, "rb");
#else
            return File(std::fopen(path.c_str(), "rb"), std::fclose);
#endif
        }

        File create_output(const std::string& path) {
#if defined(_WIN32)
            return open_windows_file(path, GENERIC_WRITE, 0, CREATE_NEW, _O_WRONLY, "wb");
#else
            return File(std::fopen(path.c_str(), "wbx"), std::fclose);
#endif
        }

        bool seek(std::FILE* file, size_t offset) {
#if defined(_WIN32)
            return _fseeki64(file, static_cast<int64_t>(offset), SEEK_SET) == 0;
#else
            return fseeko(file, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
        }

        bool size_of(std::FILE* file, size_t& size) {
#if defined(_WIN32)
            if (_fseeki64(file, 0, SEEK_END) != 0) return false;
            const auto length = _ftelli64(file);
#else
            if (fseeko(file, 0, SEEK_END) != 0) return false;
            const auto length = ftello(file);
#endif
            if (length < 0 || static_cast<uintmax_t>(length) > (std::numeric_limits<size_t>::max)()) {
                return false;
            }
            size = static_cast<size_t>(length);
            return true;
        }

        // Use the existing streaming parser with scoped file handles so rows
        // queued by a partial scan do not pin the source file on Windows.
        class WindowStream : public std::istream {
            class Buffer : public std::streambuf {
            public:
                Buffer(std::string path, size_t size, std::istream& owner)
                    : path_(std::move(path)), size_(size), owner_(owner) {}

                void rebind(std::string path) {
                    std::lock_guard<std::mutex> lock(path_mutex_);
                    path_ = std::move(path);
                }

            protected:
                // The stream parser peeks when an incomplete record fills a
                // window. Report the next byte without consuming it.
                int_type underflow() override {
                    const auto next = uflow();
                    if (!traits_type::eq_int_type(next, traits_type::eof())) --offset_;
                    return next;
                }

                int_type uflow() override {
                    char byte;
                    return xsgetn(&byte, 1) ? traits_type::to_int_type(byte) : traits_type::eof();
                }

                std::streamsize xsgetn(char* output, std::streamsize count) override {
                    const size_t expected = (std::min)(size_ - offset_, static_cast<size_t>(count));
                    if (!expected) return 0;
                    auto file = current_file();
                    if (!file || !seek(file.get(), offset_)) {
                        owner_.setstate(std::ios::badbit);
                        return 0;
                    }
                    const auto size = std::fread(output, 1, expected, file.get());
                    if (size != expected || std::ferror(file.get())) owner_.setstate(std::ios::badbit);
                    offset_ += size;
                    return static_cast<std::streamsize>(size);
                }

            private:
                File current_file() {
                    std::lock_guard<std::mutex> lock(path_mutex_);
                    return open_source(path_);
                }

                std::mutex path_mutex_;
                std::string path_;
                size_t size_;
                std::istream& owner_;
                size_t offset_ = 0;
            };

        public:
            WindowStream(const std::string& path, size_t size)
                : std::istream(nullptr), buffer_(path, size, *this) {
                rdbuf(&buffer_);
            }

            void rebind(const std::string& path) { buffer_.rebind(path); }

        private:
            Buffer buffer_;
        };

        bool bad_position(CSVError& error) {
            return internals::fail_static(error, CSVErrorCode::IndexOutOfBounds,
                "Indexed CSV position exceeds the available rows or columns.");
        }

        bool read_failed(CSVError& error) {
            return internals::fail_static(error, CSVErrorCode::ReadFailed,
                "Cannot read the indexed CSV source bytes.");
        }

        bool write_failed(CSVError& error) {
            return internals::fail_static(error, CSVErrorCode::WriteFailed,
                "Cannot write the indexed CSV destination.");
        }

        bool size_limit(CSVError& error) {
            return internals::fail_static(error, CSVErrorCode::SizeLimitExceeded,
                "Indexed CSV exceeds the supported file or row count.");
        }

        bool starts_with_bom(csv::string_view bytes) {
            CSVError error;
            bool utf8 = false;
            internals::get_bom_skip(bytes, utf8, error);
            return utf8 || static_cast<bool>(error);
        }

        struct Record {
            size_t start;
            std::uint32_t length;
            std::uint32_t fields;

            size_t end() const noexcept { return start + length; }
        };

        bool fits_record(size_t length, size_t fields) {
            return length <= internals::CSV_CHUNK_INDEX_MAX && fields <= internals::CSV_CHUNK_INDEX_MAX;
        }

        struct Piece {
            size_t first;
            size_t count;
            size_t end;
        };

        // Each piece covers consecutive stable row IDs. Indexing an untouched
        // file extends one piece. Structural edits split at their boundaries.
        class RowOrder {
        public:
            size_t size() const noexcept {
                return pieces_.empty() ? 0 : pieces_.back().end;
            }

            size_t at(size_t position) const {
                const auto it = locate(position);
                return it->first + position - (it->end - it->count);
            }

            Piece range_at(size_t position) const {
                const auto it = locate(position);
                return {it->first + position - (it->end - it->count), it->end - position, it->end};
            }

            void append(size_t id) {
                if (!pieces_.empty() && pieces_.back().first + pieces_.back().count == id) {
                    ++pieces_.back().count;
                    ++pieces_.back().end;
                } else {
                    pieces_.push_back({id, 1, size() + 1});
                }
            }

            void insert(size_t position, size_t id) {
                const size_t slot = split(position);
                pieces_.insert(pieces_.begin() + slot, {id, 1, 0});
                coalesce();
            }

            void erase(size_t position) {
                const size_t slot = isolate(position);
                pieces_.erase(pieces_.begin() + slot);
                coalesce();
            }

            void swap(size_t first, size_t second) {
                if (first == second) return;
                if (first > second) std::swap(first, second);
                const size_t left = isolate(first);
                const size_t right = isolate(second);
                std::swap(pieces_[left].first, pieces_[right].first);
                coalesce();
            }

            const std::vector<Piece>& pieces() const noexcept { return pieces_; }

        private:
            std::vector<Piece>::const_iterator locate(size_t position) const {
                return std::upper_bound(pieces_.begin(), pieces_.end(), position,
                    [](size_t index, const Piece& piece) { return index < piece.end; });
            }

            size_t split(size_t position) {
                const auto it = locate(position);
                const size_t slot = static_cast<size_t>(it - pieces_.begin());
                if (it == pieces_.end() || it->end - it->count == position) return slot;
                const size_t left_count = position - (it->end - it->count);
                const Piece right{it->first + left_count, it->count - left_count, it->end};
                pieces_.insert(pieces_.begin() + slot + 1, right);
                pieces_[slot].count = left_count;
                pieces_[slot].end = position;
                return slot + 1;
            }

            size_t isolate(size_t position) {
                const size_t slot = split(position);
                split(position + 1);
                return slot;
            }

            void coalesce() {
                size_t used = 0;
                size_t end = 0;
                for (auto piece : pieces_) {
                    end += piece.count;
                    if (used && pieces_[used - 1].first + pieces_[used - 1].count == piece.first) {
                        pieces_[used - 1].count += piece.count;
                        pieces_[used - 1].end = end;
                    } else {
                        piece.end = end;
                        pieces_[used++] = piece;
                    }
                }
                pieces_.resize(used);
            }

            std::vector<Piece> pieces_;
        };

        struct Edit {
            RowOverlay cells;
            size_t fields = 0;
        };
    }

    struct IndexedCSV::State {
        std::string source_path;
        std::unique_ptr<CSVReader> reader;
        WindowStream* scan_stream = nullptr;
        CSVError scan_error;
        size_t source_size = 0;
        size_t prefix_size = 0;
        CSVFormat format;
        char delimiter = ',';
        char quote = '"';
        bool quoting = true;
        bool bom = false;
        std::string newline = "\n";
        internals::ColNamesPtr names = std::make_shared<internals::ColNames>();
        CSVRow empty_original;
        size_t width = 0;
        std::vector<Record> records;
        RowOrder order;
        std::map<size_t, Edit> edits;
        std::map<size_t, CSVRow> inserted;
        size_t next_inserted = inserted_tag;
        mutable Page cache;
        mutable size_t cache_first = 0;
        mutable bool scan_cache = true;
        mutable bool scan_cache_used = false;
        size_t cached_source_bytes = 0;

        bool source_read(size_t offset, char* destination, size_t count, CSVError& error) const {
            if (count == 0) return true;
            auto source = open_source(source_path);
            return (source && seek(source.get(), offset) &&
                std::fread(destination, 1, count, source.get()) == count) || read_failed(error);
        }

        bool set_newline(CSVError& error) {
            if (prefix_size > (bom ? 3u : 0u)) {
                char bytes[2] = {};
                const size_t count = (std::min)(prefix_size, sizeof(bytes));
                if (!source_read(prefix_size - count, bytes, count, error)) return false;
                if (bytes[count - 1] == '\r') newline = "\r";
                if (bytes[count - 1] == '\n') newline = bytes[0] == '\r' ? "\r\n" : "\n";
                return true;
            }
            if (records.empty()) return true;
            const size_t end = records.front().end();
            char bytes[2] = {};
            if (!source_read(end, bytes, (std::min)(source_size - end, sizeof(bytes)), error)) return false;
            if (bytes[0] == '\r') newline = bytes[1] == '\n' ? "\r\n" : "\r";
            return true;
        }

        bool load_cache(size_t first, size_t requested, CSVError& error) const {
            const size_t start = records[first].start;
            size_t last = first;
            const size_t limit = first + (std::min)(requested, page_records);
            while (last + 1 < records.size() && last + 1 < limit &&
                records[last + 1].end() - start <= page_bytes) {
                ++last;
            }
            const size_t end = last + 1 < records.size() ? records[last + 1].start :
                records[last].end() + (std::min)(source_size - records[last].end(), size_t(2));
            std::vector<CSVRow> rows;
            if (!parse_window(start, end, rows, nullptr, error)) return false;
            const size_t count = last - first + 1;
            if (rows.size() < count) return read_failed(error);
            for (size_t i = 0; i < count; ++i) {
                const auto& row = rows[i];
                const auto& expected = records[first + i];
                if (row.byte_offset() != expected.start || row.size() != expected.fields ||
                    row.raw_length() != expected.length) return read_failed(error);
            }
            rows.resize(count);
            cache = std::move(rows);
            cache_first = first;
            scan_cache = false;
            return true;
        }

        bool parse_window(size_t start, size_t end, std::vector<CSVRow>& rows,
            bool* open_quote, CSVError& error) const {
            auto bytes = std::make_shared<std::string>(end - start, '\0');
            if (!source_read(start, &(*bytes)[0], bytes->size(), error)) return false;
            const auto trim = format.get_trim_chars();
            const auto flags = quoting ? internals::make_parse_flags(delimiter, quote)
                                       : internals::make_parse_flags(delimiter);
            internals::CSVParserCore<Page> core(
                flags, internals::make_ws_flags(trim.data(), trim.size()), names);
            core.parse_chunk(csv::string_view(*bytes), bytes, rows, start);
            if (open_quote) {
                const auto state = core.ending_state();
                *open_quote = state.quote_escape && !state.pending_quote;
            }
            if (end == source_size) core.end_feed();
            return true;
        }

        CSVRow original(size_t id, CSVError& error, size_t requested = 1) const {
            if (id >= inserted_tag) return empty_original;
            if (id < cache_first || id - cache_first >= cache.size()) {
                // Sequential single-row reads, including CSVWriter exports,
                // can reuse a bounded page of already indexed records.
                if (requested == 1 && !cache.empty() && id == cache_first + cache.size()) {
                    requested = page_records;
                }
                if (!load_cache(id, requested, error)) return {};
            }
            if (scan_cache) scan_cache_used = true;
            return cache[id - cache_first];
        }

        size_t base_fields(size_t id) const {
            return id < inserted_tag ? records[id].fields : inserted.find(id)->second.size();
        }

        size_t fields(size_t id) const {
            const auto edit = edits.find(id);
            return edit == edits.end() ? base_fields(id) : edit->second.fields;
        }

        CSVRow base_row(size_t id, CSVError& error, size_t requested = 1) const {
            return id < inserted_tag ? original(id, error, requested) : inserted.find(id)->second;
        }

        static csv::string_view field_at(const CSVRow& row, const RowOverlay* cells,
            size_t column, CSVError& error) {
            csv::string_view changed;
            if (cells && cells->try_get_view(column, changed)) return changed;
            return column < row.size() ? row.try_field(column, error).get_sv() : csv::string_view{};
        }

        CSVRow read(size_t id, CSVError& error, size_t requested = 1) const {
            auto row = base_row(id, error, requested);
            if (error) return {};
            const auto edit = edits.find(id);
            if (edit == edits.end()) return row;
            internals::data_frame::RowStorageBuilder builder(names);
            builder.begin_row(edit->second.fields);
            size_t bytes = 0;
            for (size_t column = 0; column < edit->second.fields; ++column) {
                const auto value = field_at(row, &edit->second.cells, column, error);
                if (value.size() > internals::CSV_CHUNK_INDEX_MAX - bytes) {
                    size_limit(error);
                    return {};
                }
                builder.append_field(value);
                bytes += value.size();
            }
            return builder.finish_row(error, row.byte_offset());
        }

        Page read_page(size_t offset, size_t count, bool original_values, CSVError& error) const {
            error.clear();
            if (offset > order.size()) {
                bad_position(error);
                return {};
            }
            count = (std::min)(count, order.size() - offset);
            Page rows;
            rows.reserve(count);
            const size_t end = offset + count;
            while (offset < end) {
                const auto piece = order.range_at(offset);
                const auto length = (std::min)(piece.count, end - offset);
                for (size_t i = 0; i < length; ++i) {
                    const size_t id = piece.first + i;
                    rows.push_back(original_values ? original(id, error, length - i)
                                                   : read(id, error, length - i));
                    if (error) return {};
                }
                offset += length;
            }
            return rows;
        }

        bool encode(const CSVRow& row, const Edit* edit, std::string& bytes,
            bool at_file_start, CSVError& error) const;
        bool emit(const std::string& destination, State* rebased, CSVError& error,
            const SaveObserver& progress = {}) const;
    };

    IndexedCSV::IndexedCSV() : state_(new State) {}
    IndexedCSV::~IndexedCSV() = default;
    IndexedCSV::IndexedCSV(IndexedCSV&&) noexcept = default;
    IndexedCSV& IndexedCSV::operator=(IndexedCSV&&) noexcept = default;

    std::unique_ptr<IndexedCSV> IndexedCSV::try_open(const std::string& path, CSVError& error, CSVFormat format) {
        error.clear();
        std::unique_ptr<IndexedCSV> result(new IndexedCSV);
        auto& state = *result->state_;
        state.source_path = path;
        auto source = open_source(path);
        if (!source || !size_of(source.get(), state.source_size)) {
            internals::fail(error, CSVErrorCode::OpenFailed,
                internals::make_prefixed_message("Cannot open the indexed CSV source: ", path));
            return nullptr;
        }
        source.reset();
        format.variable_columns(VariableColumnPolicy::KEEP);
        std::unique_ptr<WindowStream> stream(new WindowStream(path, state.source_size));
        state.scan_stream = stream.get();
        state.reader = CSVReader::try_open(std::unique_ptr<std::istream>(std::move(stream)), error, format);
        if (!state.reader) return nullptr;
        state.format = state.reader->get_format();
        if (!state.format.try_get_delim(state.delimiter, error)) return nullptr;
        state.quote = state.format.get_quote_char();
        state.quoting = state.format.is_quoting_enabled();
        state.names->set_policy(state.format.get_column_name_policy());
        state.names->set_col_names(state.reader->get_col_names());
        state.empty_original = internals::data_frame::RowStorageBuilder::make_row({}, state.names, error);
        state.width = state.names->size();
        state.bom = state.reader->utf8_bom();
        state.prefix_size = state.source_size;
        return result;
    }

    size_t IndexedCSV::try_advance(size_t max_records, CSVError& error) {
        error.clear();
        auto& state = *state_;
        if (state.scan_error) {
            error = state.scan_error;
            return 0;
        }
        if (max_records && state.reader && state.scan_cache &&
            (max_records > page_records || state.scan_cache_used || state.cache.size() == page_records ||
                state.cached_source_bytes >= page_bytes)) {
            // Startup reads share storage with the sequential parser. A scan
            // beyond the startup page does not keep that window alive.
            state.cache.clear();
            state.scan_cache = false;
        }
        size_t count = 0;
        CSVRow row;
        while (count < max_records && state.reader) {
            if (state.records.size() == inserted_tag) {
                size_limit(error);
                break;
            }
            if (!state.reader->try_read_row(row, error)) {
                if (!error) {
                    if (state.records.empty() && !state.set_newline(error)) break;
                    state.scan_stream = nullptr;
                    state.reader.reset();
                }
                break;
            }
            const size_t start = row.byte_offset();
            const size_t length = row.raw_length();
            if (start > state.source_size || length > state.source_size - start) {
                read_failed(error);
                break;
            }
            if (!fits_record(length, row.size())) {
                size_limit(error);
                break;
            }
            const size_t id = state.records.size();
            state.records.push_back({start, static_cast<std::uint32_t>(length),
                static_cast<std::uint32_t>(row.size())});
            state.order.append(id);
            state.width = (std::max)(state.width, row.size());
            ++count;
            if (id == 0) {
                state.prefix_size = start;
                if (!state.set_newline(error)) break;
            }
            if (state.scan_cache && id == page_records) {
                state.cache.clear();
                state.scan_cache = false;
            }
            if (state.scan_cache && state.cache.size() == id && state.cached_source_bytes < page_bytes) {
                state.cache.push_back(row);
                state.cached_source_bytes += length;
            }
        }
        // Files must never be published with a consumed record missing after
        // an index validation failure, even if a caller retries the scan.
        if (error) state.scan_error = error;
        return count;
    }

    bool IndexedCSV::complete() const noexcept { return !state_->reader; }
    size_t IndexedCSV::source_bytes() const noexcept { return state_->source_size; }
    size_t IndexedCSV::indexed_bytes() const noexcept {
        if (complete()) return source_bytes();
        return state_->records.empty() ? 0 : state_->records.back().end();
    }
    size_t IndexedCSV::row_count() const noexcept { return state_->order.size(); }
    const std::vector<std::string>& IndexedCSV::column_names() const noexcept { return state_->names->get_col_names(); }
    size_t IndexedCSV::column_count() const noexcept { return state_->width; }
    char IndexedCSV::delimiter() const noexcept { return state_->delimiter; }
    char IndexedCSV::quote() const noexcept { return state_->quoting ? state_->quote : '\0'; }
    bool IndexedCSV::has_bom() const noexcept { return state_->bom; }
    const std::string& IndexedCSV::newline() const noexcept { return state_->newline; }
    int IndexedCSV::header_row() const noexcept { return state_->format.get_header(); }

    size_t IndexedCSV::base_field_count(size_t row) const {
        return state_->base_fields(state_->order.at(row));
    }

    size_t IndexedCSV::try_field_count(size_t row, CSVError& error) const {
        error.clear();
        if (row >= row_count()) {
            bad_position(error);
            return 0;
        }
        return state_->fields(state_->order.at(row));
    }

    bool IndexedCSV::try_is_inserted(size_t row, CSVError& error) const {
        error.clear();
        if (row >= row_count()) return bad_position(error);
        return state_->order.at(row) >= inserted_tag;
    }

    CSVRow IndexedCSV::try_read_row(size_t row, CSVError& error) const {
        error.clear();
        if (row >= row_count()) {
            bad_position(error);
            return {};
        }
        return state_->read(state_->order.at(row), error);
    }

    IndexedCSV::Page IndexedCSV::try_read_rows(size_t offset, size_t count, CSVError& error) const {
        return state_->read_page(offset, count, false, error);
    }

    IndexedCSV::Page IndexedCSV::try_read_original_rows(size_t offset, size_t count, CSVError& error) const {
        return state_->read_page(offset, count, true, error);
    }

    CSVRow IndexedCSV::try_read_original_row(size_t row, CSVError& error) const {
        error.clear();
        if (row >= row_count()) {
            bad_position(error);
            return {};
        }
        return state_->original(state_->order.at(row), error);
    }

    std::vector<size_t> IndexedCSV::try_changed_columns(size_t row, CSVError& error) const {
        error.clear();
        if (row >= row_count()) {
            bad_position(error);
            return {};
        }
        const auto edit = state_->edits.find(state_->order.at(row));
        if (edit == state_->edits.end()) return {};
        auto columns = edit->second.cells.columns();
        std::sort(columns.begin(), columns.end());
        return columns;
    }

    std::string IndexedCSV::try_read_cell(size_t row, size_t column, CSVError& error) const {
        error.clear();
        if (row >= row_count() || column >= column_count()) {
            bad_position(error);
            return {};
        }
        const auto id = state_->order.at(row);
        const auto edit = state_->edits.find(id);
        std::string value;
        if (edit != state_->edits.end() && edit->second.cells.try_get_copy(column, value)) return value;
        if (column >= state_->base_fields(id)) return {};
        const auto base = state_->base_row(id, error);
        if (error) return {};
        return std::string(base.try_field(column, error).get_sv());
    }

    bool IndexedCSV::try_set_cell(size_t row, size_t column, std::string value, CSVError& error) {
        error.clear();
        if (row >= row_count()) return bad_position(error);
        if (column >= internals::CSV_CHUNK_INDEX_MAX) return size_limit(error);
        const size_t id = state_->order.at(row);
        const auto base = state_->base_fields(id);
        if (column < base) {
            const auto original = state_->base_row(id, error);
            if (error) return false;
            if (original.try_field(column, error).get_sv() == csv::string_view(value)) {
                const auto edit = state_->edits.find(id);
                if (edit != state_->edits.end()) {
                    edit->second.cells.erase(column);
                    if (edit->second.cells.empty()) state_->edits.erase(edit);
                }
                return true;
            }
        }
        auto& edit = state_->edits[id];
        edit.cells.set(column, std::move(value));
        edit.fields = (std::max)({edit.fields, base, column + 1});
        state_->width = (std::max)(state_->width, edit.fields);
        return true;
    }

    bool IndexedCSV::try_insert_row(size_t slot, const std::vector<std::string>& values, CSVError& error) {
        error.clear();
        if (slot > row_count()) return bad_position(error);
        if (state_->next_inserted == (std::numeric_limits<size_t>::max)()) return size_limit(error);
        size_t bytes = 0;
        for (const auto& value : values) {
            if (value.size() > internals::CSV_CHUNK_INDEX_MAX - bytes) return size_limit(error);
            bytes += value.size();
        }
        const size_t width = values.size();
        if (!fits_record(bytes, width)) return size_limit(error);
        auto row = internals::data_frame::RowStorageBuilder::make_row(values, state_->names, error);
        if (error) return false;
        const size_t id = state_->next_inserted++;
        state_->inserted.emplace(id, std::move(row));
        state_->order.insert(slot, id);
        state_->width = (std::max)(state_->width, width);
        return true;
    }

    bool IndexedCSV::try_erase_row(size_t row, CSVError& error) {
        error.clear();
        if (row >= row_count()) return bad_position(error);
        const size_t id = state_->order.at(row);
        state_->order.erase(row);
        state_->edits.erase(id);
        state_->inserted.erase(id);
        return true;
    }

    bool IndexedCSV::try_move_row(size_t from, size_t to, CSVError& error) {
        error.clear();
        if (from >= row_count() || to >= row_count()) return bad_position(error);
        if (from != to) {
            const size_t id = state_->order.at(from);
            state_->order.erase(from);
            state_->order.insert(to, id);
        }
        return true;
    }

    bool IndexedCSV::try_swap_rows(size_t first, size_t second, CSVError& error) {
        error.clear();
        if (first >= row_count() || second >= row_count()) return bad_position(error);
        state_->order.swap(first, second);
        return true;
    }

    bool IndexedCSV::State::encode(const CSVRow& row, const Edit* edit, std::string& bytes,
        bool at_file_start, CSVError& error) const {
        bytes.clear();
        const auto trim = format.get_trim_chars();
        const auto field_count = edit ? edit->fields : row.size();
        for (size_t i = 0; i < field_count; ++i) {
            const auto field = field_at(row, edit ? &edit->cells : nullptr, i, error);
            if (i) bytes.push_back(delimiter);
            const bool trimmed = !field.empty() &&
                (std::find(trim.begin(), trim.end(), field.front()) != trim.end() ||
                 std::find(trim.begin(), trim.end(), field.back()) != trim.end());
            if (trimmed) {
                return internals::fail_static(error, CSVErrorCode::InvalidFormat,
                    "The edited field starts or ends with a configured trim character.");
            }
            const bool quote_field = (i == 0 && at_file_start && starts_with_bom(csv::string_view(field))) ||
                (field_count == 1 && field.empty()) ||
                field.find(delimiter) != csv::string_view::npos ||
                field.find_first_of("\r\n") != csv::string_view::npos ||
                (quoting && field.find(quote) != csv::string_view::npos);
            if (quote_field && !quoting) {
                return internals::fail_static(error, CSVErrorCode::InvalidFormat,
                    "The edited field requires quoting, which this CSV format disables.");
            }
            if (quote_field) bytes.push_back(quote);
            for (const char character : field) {
                bytes.push_back(character);
                if (quote_field && character == quote) bytes.push_back(quote);
            }
            if (quote_field) bytes.push_back(quote);
        }
        return true;
    }

    // The projected writer shares the indexed dialect encoder and exclusive
    // destination creation. Read a bounded page at a time, with no per-record
    // edits stored for columns that have a default.
    bool internals::indexed::IndexedStorage::write_projected(
        const std::string& path, CSVError& error, const SaveObserver& progress) const {
        const auto& state = *editor_->state_;
        if (editor_->header_row() > 0 || !format_.get_col_names().empty()) {
            return fail_static(error, CSVErrorCode::UnsupportedOperation,
                "Structural saves require a first-record header or no header");
        }
        auto output = create_output(path);
        if (!output) return fail_static(error, CSVErrorCode::OpenFailed,
            "Cannot exclusively create the indexed DataFrame destination");
        const auto put = [&](const char* data, size_t size) {
            return !size || std::fwrite(data, 1, size, output.get()) == size || write_failed(error);
        };
        bool first = true;
        std::string encoded;
        if (state.bom && !put("\xEF\xBB\xBF", 3)) return false;
        const auto write_row = [&](const CSVRow& row) {
            if (!state.encode(row, nullptr, encoded, first && !state.bom, error)) return false;
            if (!first && !put(state.newline.data(), state.newline.size())) return false;
            first = false;
            return put(encoded.data(), encoded.size());
        };
        if (editor_->header_row() >= 0) {
            // Late wide records create placeholder names, not header cells.
            // Preserve explicitly supplied trailing empty fields.
            auto labels = columns();
            while (!labels.empty() && layout_[labels.size() - 1].generated) labels.pop_back();
            const auto header = data_frame::RowStorageBuilder::make_row(labels, names_, error);
            if (error || !write_row(header)) return false;
        }
        if (progress) progress(SaveStage::Writing, 0, available_rows());
        for (size_t offset = 0; offset < available_rows();) {
            const auto count = (std::min)(page_records, available_rows() - offset);
            const auto page = try_read_rows(offset, count, error);
            if (error) return false;
            for (const auto& row : page) {
                if (!write_row(row)) return false;
            }
            offset += count;
            if (progress) progress(SaveStage::Writing, offset, available_rows());
        }
        const bool terminal = state.records.empty() || state.records.back().end() != state.source_size;
        if (!first && (terminal || encoded.empty()) && !put(state.newline.data(), state.newline.size()))
            return false;
        return std::fclose(output.release()) == 0 || write_failed(error);
    }

    bool IndexedCSV::State::emit(const std::string& destination, State* rebased, CSVError& error,
        const SaveObserver& progress) const {
        auto source = open_source(source_path);
        if (!source) return read_failed(error);
        auto output = create_output(destination);
        if (!output) {
            return internals::fail(error, CSVErrorCode::OpenFailed,
                internals::make_prefixed_message("Cannot exclusively create the indexed CSV destination: ",
                    destination));
        }

        size_t written = 0;
        const auto put = [&](const char* bytes, size_t count) {
            if (count > (std::numeric_limits<size_t>::max)() - written) return size_limit(error);
            if (count && std::fwrite(bytes, 1, count, output.get()) != count) return write_failed(error);
            written += count;
            return true;
        };
        std::vector<char> buffer(64 * 1024);
        const auto copy = [&](size_t first, size_t end) {
            if (first == end) return true;
            if (!seek(source.get(), first)) return read_failed(error);
            while (first < end) {
                const size_t count = (std::min)(end - first, buffer.size());
                if (std::fread(buffer.data(), 1, count, source.get()) != count) return read_failed(error);
                if (!put(buffer.data(), count)) return false;
                first += count;
            }
            return true;
        };
        const auto read_at = [&](size_t offset, char* bytes, size_t count) {
            return !count || (seek(source.get(), offset) &&
                std::fread(bytes, 1, count, source.get()) == count) || read_failed(error);
        };
        const auto next_offset = [&](size_t id) {
            return id + 1 < records.size() ? records[id + 1].start : source_size;
        };
        bool pending_cr = false;
        const auto separate = [&](char first) {
            // A relocated blank LF record must not be absorbed into the
            // preceding record's lone CR separator.
            if (pending_cr && first == '\n' && !put("\n", 1)) return false;
            pending_cr = false;
            return true;
        };
        const auto track_separator = [&](size_t start, size_t end) {
            char separator = '\0';
            if (end - start == 1 && !read_at(start, &separator, 1)) return false;
            pending_cr = separator == '\r';
            return true;
        };
        const auto rebase = [&](size_t start, std::uint32_t length, std::uint32_t width) {
            if (!rebased) return;
            rebased->order.append(rebased->records.size());
            rebased->records.push_back({start, length, width});
            rebased->width = (std::max)(rebased->width, static_cast<size_t>(width));
        };

        const bool prefix_has_record = prefix_size > (bom ? 3u : 0u);
        bool terminal_separator = true;
        if (!records.empty()) {
            terminal_separator = records.back().end() != source_size;
        } else if (prefix_has_record) {
            char last = '\0';
            if (!read_at(prefix_size - 1, &last, 1)) return false;
            terminal_separator = last == '\r' || last == '\n';
        }
        if (!copy(0, prefix_size)) return false;
        if (prefix_has_record) {
            if (records.empty() && !terminal_separator && order.size()) {
                if (!put(newline.data(), newline.size())) return false;
                pending_cr = newline == "\r";
            } else if (!track_separator(prefix_size - 1, prefix_size)) {
                return false;
            }
        }
        if (rebased) {
            rebased->records.reserve(order.size());
            rebased->prefix_size = written;
        }

        // A clean run is transferred as one contiguous byte interval. Only
        // its boundary may need adjusting when the original EOF row moves.
        size_t position = 0;
        size_t reported = 0;
        if (progress) progress(SaveStage::Writing, 0, order.size());
        bool checked_final_quote = false;
        bool repair_final_quote = false;
        std::string encoded;
        for (const auto& piece : order.pieces()) {
            size_t id = piece.first;
            const size_t piece_end = id + piece.count;
            auto edit = edits.lower_bound(id);
            while (id < piece_end) {
                if (progress && position - reported >= progress_records) {
                    progress(SaveStage::Writing, position, order.size());
                    reported = position;
                }
                const bool source_row = id < inserted_tag;
                bool rewrite_at_start = false;
                if (source_row && written == 0 && id != 0) {
                    // Data from a later row may look like a BOM at byte zero.
                    const auto& record = records[id];
                    char head[4];
                    const size_t size = (std::min)(size_t(record.length), sizeof(head));
                    if (!read_at(record.start, head, size)) return false;
                    rewrite_at_start = starts_with_bom(csv::string_view(head, size));
                }
                size_t run_end = id;
                if (source_row && !rewrite_at_start) {
                    run_end = edit == edits.end() ? piece_end : (std::min)(piece_end, edit->first);
                    if (quoting && !terminal_separator && run_end == records.size() &&
                        position + run_end - id < order.size()) {
                        // The permissive parser accepts an unclosed quote at
                        // physical EOF. Re-encode that row if it moves earlier,
                        // or it will consume any rows that follow it.
                        if (!checked_final_quote) {
                            std::vector<CSVRow> unused;
                            if (!parse_window(records.back().start, source_size, unused,
                                &repair_final_quote, error)) return false;
                            checked_final_quote = true;
                        }
                        if (repair_final_quote) --run_end;
                    }
                }
                if (id < run_end) {
                    const size_t count = run_end - id;
                    const auto& first = records[id];
                    const auto& last = records[run_end - 1];
                    const bool last_output = position + count == order.size();
                    const bool needs_separator = !last_output || terminal_separator || last.fields == 0;
                    const size_t source_end = next_offset(run_end - 1);
                    if (pending_cr) {
                        char first_byte = newline.front();
                        if (first.start < next_offset(id) &&
                            !read_at(first.start, &first_byte, 1)) return false;
                        if (!separate(first_byte)) return false;
                    }
                    const size_t start = written;
                    // Report inside long clean spans without splitting the
                    // logical run or changing its separator and EOF handling.
                    size_t cursor = first.start;
                    if (progress) {
                        for (size_t n = progress_records; n < count; n += progress_records) {
                            const size_t next = records[id + n].start;
                            if (!copy(cursor, next)) return false;
                            cursor = next;
                            reported = position + n;
                            progress(SaveStage::Writing, reported, order.size());
                        }
                    }
                    if (!copy(cursor, needs_separator ? source_end : last.end())) return false;
                    if (needs_separator) {
                        if (source_end != last.end()) {
                            if (!track_separator(last.end(), source_end)) return false;
                        } else {
                            if (!put(newline.data(), newline.size())) return false;
                            pending_cr = newline == "\r";
                        }
                    }
                    if (rebased) {
                        for (size_t current = id; current < run_end; ++current) {
                            const auto& record = records[current];
                            rebase(start + (record.start - first.start), record.length, record.fields);
                        }
                    }
                    id = run_end;
                    position += count;
                    continue;
                }

                const auto row = base_row(id, error);
                const auto* changes = edit != edits.end() && edit->first == id ? &edit->second : nullptr;
                const auto field_count = changes ? changes->fields : row.size();
                if (error || !encode(row, changes, encoded, written == 0, error)) return false;
                if (!fits_record(encoded.size(), field_count)) return size_limit(error);
                const size_t end = source_row ? records[id].end() : 0;
                const size_t separator_size = source_row ? next_offset(id) - end : 0;
                if (pending_cr) {
                    char first_byte = encoded.empty() ? newline.front() : encoded.front();
                    if (encoded.empty() && separator_size && !read_at(end, &first_byte, 1)) {
                        return false;
                    }
                    if (!separate(first_byte)) return false;
                }
                const size_t start = written;
                if (!put(encoded.data(), encoded.size())) return false;
                rebase(start, static_cast<std::uint32_t>(encoded.size()),
                    static_cast<std::uint32_t>(field_count));
                ++position;
                if (position < order.size() || terminal_separator || field_count == 0) {
                    if (separator_size) {
                        if (!copy(end, end + separator_size) ||
                            !track_separator(end, end + separator_size)) return false;
                    } else {
                        if (!put(newline.data(), newline.size())) return false;
                        pending_cr = newline == "\r";
                    }
                }
                if (edit != edits.end() && edit->first == id) ++edit;
                ++id;
            }
        }

        if (std::fclose(output.release()) != 0) return write_failed(error);
        if (progress && position) progress(SaveStage::Writing, position, order.size());
        if (rebased) {
            rebased->source_path = destination;
            rebased->source_size = written;
            rebased->format = format;
            rebased->delimiter = delimiter;
            rebased->quote = quote;
            rebased->quoting = quoting;
            rebased->bom = bom;
            rebased->newline = newline;
        }
        return true;
    }

    bool IndexedCSV::try_write(const std::string& destination, CSVError& error) {
        try_advance((std::numeric_limits<size_t>::max)(), error);
        return !error && state_->emit(destination, nullptr, error);
    }

    bool IndexedCSV::finish_scan(SaveStage stage, const SaveObserver& progress, CSVError& error) {
        if (!progress || complete()) {
            try_advance((std::numeric_limits<size_t>::max)(), error);
            return !error;
        }
        do {
            progress(stage, indexed_bytes(), source_bytes());
            try_advance(progress_records, error);
            if (error) return false;
        } while (!complete());
        progress(stage, source_bytes(), source_bytes());
        return true;
    }

    std::unique_ptr<IndexedCSV> IndexedCSV::try_write_and_open(const std::string& destination, CSVError& error,
        const SaveObserver& progress) {
        if (!finish_scan(SaveStage::Indexing, progress, error)) return nullptr;
        std::unique_ptr<IndexedCSV> result(new IndexedCSV);
        result->state_->names = state_->names;
        result->state_->empty_original = state_->empty_original;
        result->state_->width = result->state_->names->size();
        if (!state_->emit(destination, result->state_.get(), error, progress)) return nullptr;
        return result;
    }

    void IndexedCSV::rebind_source(std::string path) {
        if (state_->scan_stream) state_->scan_stream->rebind(path);
        state_->source_path = std::move(path);
    }

#if CSV_EXCEPTIONS_ENABLED
    IndexedCSV::IndexedCSV(const std::string& path, CSVFormat format) {
        auto opened = internals::checked_call([&](CSVError& error) {
            return try_open(path, error, std::move(format));
        });
        state_ = std::move(opened->state_);
    }

    size_t IndexedCSV::advance(size_t max_records) {
        return internals::checked_call([&](CSVError& error) { return try_advance(max_records, error); });
    }

    size_t IndexedCSV::field_count(size_t row) const {
        return internals::checked_call([&](CSVError& error) { return try_field_count(row, error); });
    }

    bool IndexedCSV::is_inserted(size_t row) const {
        return internals::checked_call([&](CSVError& error) { return try_is_inserted(row, error); });
    }

    CSVRow IndexedCSV::read_row(size_t row) const {
        return internals::checked_call([&](CSVError& error) { return try_read_row(row, error); });
    }

    IndexedCSV::Page IndexedCSV::read_rows(size_t offset, size_t count) const {
        return internals::checked_call([&](CSVError& error) { return try_read_rows(offset, count, error); });
    }

    CSVRow IndexedCSV::read_original_row(size_t row) const {
        return internals::checked_call([&](CSVError& error) { return try_read_original_row(row, error); });
    }

    IndexedCSV::Page IndexedCSV::read_original_rows(size_t offset, size_t count) const {
        return internals::checked_call([&](CSVError& error) {
            return try_read_original_rows(offset, count, error);
        });
    }

    std::vector<size_t> IndexedCSV::changed_columns(size_t row) const {
        return internals::checked_call([&](CSVError& error) { return try_changed_columns(row, error); });
    }

    std::string IndexedCSV::read_cell(size_t row, size_t column) const {
        return internals::checked_call([&](CSVError& error) { return try_read_cell(row, column, error); });
    }

    void IndexedCSV::set_cell(size_t row, size_t column, std::string value) {
        internals::checked_call([&](CSVError& error) {
            return try_set_cell(row, column, std::move(value), error);
        });
    }

    void IndexedCSV::insert_row(size_t slot, const std::vector<std::string>& values) {
        internals::checked_call([&](CSVError& error) { return try_insert_row(slot, values, error); });
    }

    void IndexedCSV::erase_row(size_t row) {
        internals::checked_call([&](CSVError& error) { return try_erase_row(row, error); });
    }

    void IndexedCSV::move_row(size_t from, size_t to) {
        internals::checked_call([&](CSVError& error) { return try_move_row(from, to, error); });
    }

    void IndexedCSV::swap_rows(size_t first, size_t second) {
        internals::checked_call([&](CSVError& error) { return try_swap_rows(first, second, error); });
    }

    void IndexedCSV::write(const std::string& destination) {
        internals::checked_call([&](CSVError& error) { return try_write(destination, error); });
    }

    std::unique_ptr<IndexedCSV> IndexedCSV::write_and_open(const std::string& destination,
        const SaveObserver& progress) {
        return internals::checked_call([&](CSVError& error) { return try_write_and_open(destination, error, progress); });
    }

#endif
}
