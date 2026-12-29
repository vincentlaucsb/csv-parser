#include "state.hpp"
#include "io.hpp"
#include "csv_document.hpp"

#include <internal/data_frame/row_storage.hpp>
#include <internal/parser/driver.hpp>

namespace csv {
namespace internals {
namespace indexed {
    constexpr size_t progress_records = 4096;

    static bool write_failed(CSVError& error) {
        return internals::fail_static(error, CSVErrorCode::WriteFailed,
            "Cannot write the indexed CSV destination.");
    }

    static bool starts_with_bom(csv::string_view bytes) {
        CSVError error;
        bool utf8 = false;
        internals::get_bom_skip(bytes, utf8, error);
        return utf8 || static_cast<bool>(error);
    }
}
}

    namespace indexed = internals::indexed;

    bool IndexedCSV::State::encode(const CSVRow& row, const indexed::Edit* edit, std::string& bytes,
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
            const bool quote_field = (i == 0 && at_file_start && indexed::starts_with_bom(csv::string_view(field))) ||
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
        auto source = indexed::open_source(source_path);
        if (!source) return indexed::read_failed(error);

        // A header can end at EOF inside a quoted field, even if its last
        // byte is a newline. Before adding the first row, check the same
        // quote state used when moving an unterminated data record.
        const bool first_data = records.empty() && order.size() && format.get_header() >= 0;
        const size_t bom_size = bom ? 3u : 0u;
        bool close_header = false;
        if (first_data) {
            size_t start = bom_size;
            if (format.get_header() > 0) {
                // Locate the header without retaining the whole preamble.
                auto probe = format;
                probe.header_row(format.get_header() - 1).threading(false);
                auto header_reader = CSVReader::try_open(source_path, error, probe);
                if (!header_reader) return false;
                CSVRow header;
                if (!header_reader->try_read_row(header, error)) {
                    if (error) return false;
                    return internals::fail_static(error, CSVErrorCode::InvalidFormat,
                        "Cannot append data after a preamble with no header record.");
                }
                start = header.byte_offset();
            }
            if (quoting && start < prefix_size) {
                Page unused;
                if (!parse_window(start, prefix_size, unused, &close_header, error)) return false;
            }
        }

        auto output = indexed::create_output(destination);
        if (!output) {
            return internals::fail(error, CSVErrorCode::OpenFailed,
                internals::make_prefixed_message("Cannot exclusively create the indexed CSV destination: ",
                    destination));
        }

        size_t written = 0;
        const auto put = [&](const char* bytes, size_t count) {
            if (count > (std::numeric_limits<size_t>::max)() - written) return indexed::size_limit(error);
            if (count && std::fwrite(bytes, 1, count, output.get()) != count) return indexed::write_failed(error);
            written += count;
            return true;
        };
        std::vector<char> buffer(64 * 1024);
        const auto copy = [&](size_t first, size_t end) {
            if (first == end) return true;
            if (!indexed::seek(source.get(), first)) return indexed::read_failed(error);
            while (first < end) {
                const size_t count = (std::min)(end - first, buffer.size());
                if (std::fread(buffer.data(), 1, count, source.get()) != count) return indexed::read_failed(error);
                if (!put(buffer.data(), count)) return false;
                first += count;
            }
            return true;
        };
        const auto read_at = [&](size_t offset, char* bytes, size_t count) {
            return !count || (indexed::seek(source.get(), offset) &&
                std::fread(bytes, 1, count, source.get()) == count) || indexed::read_failed(error);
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

        const bool prefix_has_record = prefix_size > bom_size;
        bool terminal_separator = true;
        if (!records.empty()) {
            terminal_separator = records.back().end() != source_size;
        } else if (prefix_has_record) {
            char last = '\0';
            if (!read_at(prefix_size - 1, &last, 1)) return false;
            terminal_separator = !close_header && (last == '\r' || last == '\n');
        }
        if (!copy(0, prefix_size)) return false;
        if (close_header && !put(&quote, 1)) return false;
        // An empty file with header_row(0) needs an empty header record
        // of its own. Otherwise the next reader consumes the first edit.
        if (first_data && (!prefix_has_record || !terminal_separator)) {
            if (!put(newline.data(), newline.size())) return false;
            pending_cr = newline == "\r";
        } else if (prefix_has_record && !track_separator(prefix_size - 1, prefix_size)) {
            return false;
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
                if (progress && position - reported >= indexed::progress_records) {
                    progress(SaveStage::Writing, position, order.size());
                    reported = position;
                }
                const bool source_row = id < indexed::inserted_tag;
                bool rewrite_at_start = false;
                if (source_row && written == 0 && id != 0) {
                    // Data from a later row may look like a BOM at byte zero.
                    const auto& record = records[id];
                    char head[4];
                    const size_t size = (std::min)(size_t(record.length), sizeof(head));
                    if (!read_at(record.start, head, size)) return false;
                    rewrite_at_start = indexed::starts_with_bom(csv::string_view(head, size));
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
                        for (size_t n = indexed::progress_records; n < count; n += indexed::progress_records) {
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
                if (!indexed::fits_record(encoded.size(), field_count)) return indexed::size_limit(error);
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

        if (std::fclose(output.release()) != 0) return indexed::write_failed(error);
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
            try_advance(indexed::progress_records, error);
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

#if CSV_EXCEPTIONS_ENABLED
    void IndexedCSV::write(const std::string& destination) {
        internals::checked_call([&](CSVError& error) { return try_write(destination, error); });
    }

    std::unique_ptr<IndexedCSV> IndexedCSV::write_and_open(const std::string& destination,
        const SaveObserver& progress) {
        return internals::checked_call([&](CSVError& error) { return try_write_and_open(destination, error, progress); });
    }
#endif
}
