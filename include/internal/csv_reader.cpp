/** @file
 *  @brief Defines functionality needed for basic CSV parsing
 */

#include "csv_reader.hpp"

namespace csv {
    void CSVReader::open_file(csv::string_view filename, const CSVFormat& format) {
#if defined(__EMSCRIPTEN__)
        owned_stream.reset(new std::ifstream(std::string(filename), std::ios::binary));
        if (!*owned_stream) {
            internals::fail(error_, CSVErrorCode::OpenFailed,
                internals::make_prefixed_message(internals::ERROR_CANNOT_OPEN_FILE, filename));
            return;
        }
        init_from_stream(*owned_stream, format);
#else
        init_parser(std::unique_ptr<internals::parser::CSVParserDriverBase>(
            new internals::parser::MmapParser(filename, format, col_names)));
#endif
    }

    std::unique_ptr<CSVReader> CSVReader::try_open(
        csv::string_view filename, CSVError& error, const CSVFormat& format) {
        error.clear();
        std::unique_ptr<CSVReader> reader(new CSVReader(format, initialize_tag{}));
        reader->open_file(filename, format);
        error = reader->error_;
        return error ? nullptr : std::move(reader);
    }

    std::unique_ptr<CSVReader> CSVReader::try_open(
        std::unique_ptr<std::istream> source, CSVError& error, const CSVFormat& format) {
        error.clear();
        if (!source) {
            internals::fail_static(error, CSVErrorCode::InvalidArgument, internals::ERROR_READER_NULL_STREAM);
            return nullptr;
        }
        std::unique_ptr<CSVReader> reader(new CSVReader(format, initialize_tag{}));
        reader->owned_stream = std::move(source);
        reader->init_from_stream(*reader->owned_stream, format);
        error = reader->error_;
        return error ? nullptr : std::move(reader);
    }

#ifdef _MSC_VER
#pragma region Reading helpers
#endif
    bool CSVReader::wait_for_rows() {
        // A request can complete without a row. Only the consumer removes rows,
        // so once one is available the caller can safely consume it.
        do {
            if (!request_rows(*records, [this](SourceRead mode) { parser->next(_chunk_size, mode); })) return false;
        } while (!records->has_rows());
        return true;
    }

    bool CSVReader::source_can_read_more() {
        // Callers join the scheduler before inspecting parser state.
        if (parser->error()) { error_ = parser->error(); return false; }
        if (parser->eof()) return false;
        if (_read_requested) {
            return internals::fail(error_, CSVErrorCode::RowTooLarge,
                internals::make_row_larger_than_chunk_message(_chunk_size));
        }
        return true;
    }

#ifdef _MSC_VER
#pragma endregion Reading helpers
#endif

#ifdef _MSC_VER
#pragma region Format and header helpers
#endif
    void CSVReader::init_parser(
        std::unique_ptr<internals::parser::CSVParserDriverBase> parser_impl
    ) {
        if (parser_impl->error()) {
            error_ = parser_impl->error();
            return;
        }
        auto resolved = parser_impl->get_resolved_format();
        this->_format = resolved.format;
        this->_chunk_size = this->_format.get_chunk_size();
        this->n_cols = resolved.n_cols;

        if (!this->_format.col_names.empty()) {
            this->set_col_names(this->_format.col_names);
        }

        this->parser = std::move(parser_impl);
        this->parser->set_output(*records);
        this->initial_read();
    }

    CSVFormat CSVReader::get_format() const {
        CSVFormat new_format = this->_format;

        // Since users are normally not allowed to set
        // column names and header row simulatenously,
        // we will set the backing variables directly here
        new_format.col_names = this->col_names->get_col_names();
        new_format.header = this->_format.header;

        return new_format;
    }

    void CSVReader::initial_read() {
        // Issue #337: A single read window may end before the header row when
        // earlier rows are long, so keep reading until the header is consumed.
        size_t remaining = _format.header < 0 ? 0 : static_cast<size_t>(_format.header) + 1;
        do {
            parser->next_header(_chunk_size, remaining);
            if (parser->error()) {
                error_ = parser->error();
                return;
            }
            if (remaining && records->empty() && !parser->eof()) {
                internals::fail(error_, CSVErrorCode::RowTooLarge,
                    internals::make_row_larger_than_chunk_message(this->_chunk_size));
                return;
            }
            while (remaining && !records->empty()) {
                CSVRow row = records->pop_front();
                if (--remaining == 0 && col_names->empty()) set_col_names(row);
            }
        } while (remaining && !parser->eof());
    }

    /** Install the active column names for this reader. */
    void CSVReader::set_col_names(const std::vector<std::string>& names)
    {
        this->col_names->set_policy(this->_format.get_column_name_policy());
        this->col_names->set_col_names(names);
        this->n_cols = names.size();
        record_binding_.reset();
    }
#ifdef _MSC_VER
#pragma endregion Format and header helpers
#endif

#ifdef _MSC_VER
#pragma region Reading helpers
#endif
    bool CSVReader::accept_width(size_t width, csv::string_view raw) {
        const auto policy = this->_format.variable_column_policy;
        if (policy == VariableColumnPolicy::KEEP_NON_EMPTY) return width != 0;
        if (width == n_cols) return true;
        if (policy == VariableColumnPolicy::THROW) {
            return internals::fail(error_, CSVErrorCode::RowLengthMismatch,
                internals::make_prefixed_message(width < n_cols ? internals::ERROR_ROW_TOO_SHORT
                    : internals::ERROR_ROW_TOO_LONG, raw));
        }
        return policy != VariableColumnPolicy::IGNORE_ROW;
    }

#if CSV_ENABLE_THREADS
    bool CSVReader::accept_bound_width(size_t width, size_t offset, size_t length) {
        if (_format.variable_column_policy != VariableColumnPolicy::THROW || width == n_cols) {
            return accept_width(width, {});
        }
        read_scheduler_.join();
        return accept_width(width, parser->resident_text(offset).substr(0, length));
    }
#endif

    void CSVReader::drain_rows_into_chunk(std::vector<CSVRow>& out, size_t max_rows) {
        const auto append = [this, &out](CSVRow&& row) {
            if (accept_ordinary_row(row)) {
                out.push_back(std::move(row));
                ++_n_rows;
            }
        };
        const size_t remaining = max_rows - out.size();
#if CSV_ENABLE_THREADS
        if (!records->has_detached_rows()) {
            records->detach_for_chunk(remaining);
            batch_acquired(*records, [this](SourceRead mode) { parser->next(_chunk_size, mode); });
        }
        const size_t count = std::min(remaining, records->detached_size());
#else
        const size_t count = std::min(remaining, records->size());
#endif
        const size_t needed = out.size() + count;
        if (out.capacity() < needed) {
            const size_t limit = std::min(max_rows, out.max_size());
            const size_t growth = std::min(out.capacity(), limit - out.capacity());
            out.reserve(std::max(needed, out.capacity() + growth));
        }
#if CSV_ENABLE_THREADS
        for (size_t i = 0; i < count && !error_; ++i)
            append(records->pop_detached());
#else
        _read_requested = false;
        for (size_t i = 0; i < count && !error_; ++i)
            append(records->pop_front());
#endif
    }

    void CSVReader::finish_bound_read() {
#if CSV_ENABLE_THREADS
        if (active_queue_) {
            read_scheduler_.join();
            if (!error_) {
                size_t offset = 0;
                if (next_offset_(active_queue_.get(), offset)) {
                    // Unread records still have their original bytes in the resident window.
                    parser->resume_at_record(offset);
                    read_scheduler_.clear_exception();
                }
                read_scheduler_.rethrow_exception_if_any();
            }
            active_queue_.reset();
            _read_requested = false;
        }
#endif
        active_plan_.reset();
    }

    bool CSVReader::read_buffered_row_for_binding(CSVRow& row) {
        finish_bound_read();
        do {
            while (records->has_rows()) {
                CSVRow candidate = pop_ordinary_row();
                if (accept_ordinary_row(candidate)) {
                    row = std::move(candidate);
                    return true;
                }
                if (error_) return false;
            }
            read_scheduler_.join();
        } while (records->has_rows());
        read_scheduler_.rethrow_exception_if_any();
        if (_read_requested) source_can_read_more();
        return false;
    }
#ifdef _MSC_VER
#pragma endregion Reading helpers
#endif

#ifdef _MSC_VER
#pragma region Worker reading methods
#endif

    bool CSVReader::read_csv(size_t bytes) {
        // Protected entry point for derived readers. Preserve worker completion
        // notification on both normal and exceptional exits.
        if (active_plan_) finish_bound_read();
        read_scheduler_.join();
        read_scheduler_.rethrow_exception_if_any();
        // Ordinary queued rows still own their source window. Leave them in
        // place until the consumer drains them.
        if (records->has_rows() || error_ || !parser || parser->eof() || bytes == 0) return true;
        publish_rows(*records, [this, bytes] {
            parser->set_output(*records);
            // A smaller request can leave a record for a later full-budget read.
            parser->next(std::min(bytes, _chunk_size));
        });
        return true;
    }

    bool CSVReader::try_read_row(CSVRow& row, CSVError& error) {
        error.clear();
        if (active_plan_) finish_bound_read();
        while (this->check_for_rows()) {
            CSVRow candidate = pop_ordinary_row();
            if (accept_ordinary_row(candidate)) {
                row = std::move(candidate);
                ++_n_rows;
                return true;
            }
        }

        error = error_;
        return false;
    }

    bool CSVReader::try_has_next_row(CSVError& error) {
        error.clear();
        if (active_plan_) finish_bound_read();
        while (this->check_for_rows()) {
            CSVRow candidate;
            if (!this->records->try_copy_front(candidate)) {
                continue;
            }

            if (this->row_is_returnable(candidate)) {
                return true;
            }

            if (error_) {
                error = error_;
                return false;
            }

            // Keep this lookahead loop separate from try_read_row(): only callers
            // requesting a peek should pay for a front-row copy. Under the
            // single-consumer contract, the copied front remains first until
            // this discard, including when it belongs to a detached batch.
            pop_ordinary_row();
            ++physical_record_;
        }

        error = error_;
        return false;
    }

    bool CSVReader::try_read_chunk(std::vector<CSVRow>& out, size_t max_rows, CSVError& error) {
        error.clear();
        out.clear();

        if (max_rows == 0) {
            return internals::fail_static(error, CSVErrorCode::InvalidArgument, "read_chunk() requires a non-zero row count.");
        }
        if (active_plan_) finish_bound_read();

        while (out.size() < max_rows) {
            if (check_for_rows()) {
                this->drain_rows_into_chunk(out, max_rows);
                if (error_) { error = error_; return false; }
            }
            else { error = error_; return !error && !out.empty(); }
        }

        return true;
    }
#if CSV_EXCEPTIONS_ENABLED
    bool CSVReader::has_next_row() {
        CSVError error;
        const bool has_row = try_has_next_row(error);
        internals::throw_error(error);
        return has_row;
    }

    bool CSVReader::read_row(CSVRow& row) {
        CSVError error;
        const bool read = try_read_row(row, error);
        internals::throw_error(error);
        return read;
    }

    bool CSVReader::read_chunk(std::vector<CSVRow>& out, size_t max_rows) {
        if (max_rows == 0) { out.clear(); return false; }
        CSVError error;
        const bool read = try_read_chunk(out, max_rows, error);
        internals::throw_error(error);
        return read;
    }
#endif
#ifdef _MSC_VER
#pragma endregion Worker reading methods
#endif
}
