#include "state.hpp"
#include "io.hpp"

#include <internal/data_frame/row_storage.hpp>
#include <istream>
#include <mutex>
#include <streambuf>
#include <utility>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

namespace csv {
namespace internals {
namespace indexed {
#if defined(_WIN32)
    static File open_windows_file(const std::string& path, DWORD access, DWORD sharing,
        DWORD disposition, int descriptor_flags, const char* mode) {
        const auto handle = CreateFileA(path.c_str(), access, sharing,
            nullptr, disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) return File();
        const int descriptor = _open_osfhandle(reinterpret_cast<intptr_t>(handle),
            descriptor_flags | _O_BINARY);
        if (descriptor == -1) {
            CloseHandle(handle);
            return File();
        }
        std::FILE* file = _fdopen(descriptor, mode);
        if (!file) _close(descriptor);
        return File(file);
    }
#endif

    File open_source(const std::string& path) {
#if defined(_WIN32)
        return open_windows_file(path, GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            OPEN_EXISTING, _O_RDONLY, "rb");
#else
        return File(std::fopen(path.c_str(), "rb"));
#endif
    }

    File create_output(const std::string& path) {
#if defined(_WIN32)
        return open_windows_file(path, GENERIC_WRITE, 0, CREATE_NEW, _O_WRONLY, "wb");
#else
        return File(std::fopen(path.c_str(), "wbx"));
#endif
    }

    bool seek(std::FILE* file, size_t offset) {
#if defined(_WIN32)
        return _fseeki64(file, static_cast<int64_t>(offset), SEEK_SET) == 0;
#else
        return fseeko(file, static_cast<off_t>(offset), SEEK_SET) == 0;
#endif
    }

    static bool size_of(std::FILE* file, size_t& size) {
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

    void RowOrder::insert(size_t position, size_t id) {
        const size_t slot = split(position);
        pieces_.insert(pieces_.begin() + slot, {id, 1, 0});
        coalesce();
    }

    void RowOrder::erase(size_t position) {
        const size_t slot = isolate(position);
        pieces_.erase(pieces_.begin() + slot);
        coalesce();
    }

    void RowOrder::swap(size_t first, size_t second) {
        if (first == second) return;
        if (first > second) std::swap(first, second);
        const size_t left = isolate(first);
        const size_t right = isolate(second);
        std::swap(pieces_[left].first, pieces_[right].first);
        coalesce();
    }

    size_t RowOrder::split(size_t position) {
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

    size_t RowOrder::isolate(size_t position) {
        const size_t slot = split(position);
        split(position + 1);
        return slot;
    }

    void RowOrder::coalesce() {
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
}
}

    namespace indexed = internals::indexed;

    bool IndexedCSV::State::set_newline(CSVError& error) {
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

    IndexedCSV::IndexedCSV() : state_(new State) {}
    IndexedCSV::~IndexedCSV() = default;
    IndexedCSV::IndexedCSV(IndexedCSV&&) noexcept = default;
    IndexedCSV& IndexedCSV::operator=(IndexedCSV&&) noexcept = default;

    std::unique_ptr<IndexedCSV> IndexedCSV::try_open(const std::string& path, CSVError& error, CSVFormat format) {
        error.clear();
        std::unique_ptr<IndexedCSV> result(new IndexedCSV);
        auto& state = *result->state_;
        state.source_path = path;
        auto source = indexed::open_source(path);
        if (!source || !indexed::size_of(source.get(), state.source_size)) {
            internals::fail(error, CSVErrorCode::OpenFailed,
                internals::make_prefixed_message("Cannot open the indexed CSV source: ", path));
            return nullptr;
        }
        source.reset();
        format.variable_columns(VariableColumnPolicy::KEEP);
        std::unique_ptr<indexed::WindowStream> stream(new indexed::WindowStream(path, state.source_size));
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
            (max_records > indexed::page_records || state.scan_cache_used || state.cache.size() == indexed::page_records ||
                state.cached_source_bytes >= indexed::page_bytes)) {
            // Startup reads share storage with the sequential parser. A scan
            // beyond the startup page does not keep that window alive.
            state.cache.clear();
            state.scan_cache = false;
        }
        size_t count = 0;
        CSVRow row;
        while (count < max_records && state.reader) {
            if (state.records.size() == indexed::inserted_tag) {
                indexed::size_limit(error);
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
                indexed::read_failed(error);
                break;
            }
            if (!indexed::fits_record(length, row.size())) {
                indexed::size_limit(error);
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
            if (state.scan_cache && id == indexed::page_records) {
                state.cache.clear();
                state.scan_cache = false;
            }
            if (state.scan_cache && state.cache.size() == id && state.cached_source_bytes < indexed::page_bytes) {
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
            indexed::bad_position(error);
            return 0;
        }
        return state_->fields(state_->order.at(row));
    }

    bool IndexedCSV::try_is_inserted(size_t row, CSVError& error) const {
        error.clear();
        if (row >= row_count()) return indexed::bad_position(error);
        return state_->order.at(row) >= indexed::inserted_tag;
    }

    std::vector<size_t> IndexedCSV::try_changed_columns(size_t row, CSVError& error) const {
        error.clear();
        if (row >= row_count()) {
            indexed::bad_position(error);
            return {};
        }
        const auto edit = state_->edits.find(state_->order.at(row));
        if (edit == state_->edits.end()) return {};
        auto columns = edit->second.cells.columns();
        std::sort(columns.begin(), columns.end());
        return columns;
    }

    bool IndexedCSV::try_set_cell(size_t row, size_t column, std::string value, CSVError& error) {
        error.clear();
        if (row >= row_count()) return indexed::bad_position(error);
        if (column >= internals::CSV_CHUNK_INDEX_MAX) return indexed::size_limit(error);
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
        if (slot > row_count()) return indexed::bad_position(error);
        if (state_->next_inserted == (std::numeric_limits<size_t>::max)()) return indexed::size_limit(error);
        size_t bytes = 0;
        for (const auto& value : values) {
            if (value.size() > internals::CSV_CHUNK_INDEX_MAX - bytes) return indexed::size_limit(error);
            bytes += value.size();
        }
        const size_t width = values.size();
        if (!indexed::fits_record(bytes, width)) return indexed::size_limit(error);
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
        if (row >= row_count()) return indexed::bad_position(error);
        const size_t id = state_->order.at(row);
        state_->order.erase(row);
        state_->edits.erase(id);
        state_->inserted.erase(id);
        return true;
    }

    bool IndexedCSV::try_move_row(size_t from, size_t to, CSVError& error) {
        error.clear();
        if (from >= row_count() || to >= row_count()) return indexed::bad_position(error);
        if (from != to) {
            const size_t id = state_->order.at(from);
            state_->order.erase(from);
            state_->order.insert(to, id);
        }
        return true;
    }

    bool IndexedCSV::try_swap_rows(size_t first, size_t second, CSVError& error) {
        error.clear();
        if (first >= row_count() || second >= row_count()) return indexed::bad_position(error);
        state_->order.swap(first, second);
        return true;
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

    std::vector<size_t> IndexedCSV::changed_columns(size_t row) const {
        return internals::checked_call([&](CSVError& error) { return try_changed_columns(row, error); });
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
#endif
}
