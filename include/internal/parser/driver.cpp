#include "driver.hpp"

#include <system_error>

namespace csv {
    namespace internals {
        namespace parser {
#if defined(__EMSCRIPTEN__)
        // Opens the file and delegates to the template overload to avoid duplicating the read/resize logic.
        std::string get_csv_head_stream(csv::string_view filename, CSVError& error) {
            error.clear();
            std::ifstream infile(std::string(filename), std::ios::binary);
            if (!infile.is_open()) {
                fail(error, CSVErrorCode::OpenFailed, make_prefixed_message(ERROR_CANNOT_OPEN_FILE, filename));
                return {};
            }
            return get_csv_head_stream(infile, error);
        }
#endif

#if !defined(__EMSCRIPTEN__)
        std::pair<std::string, size_t> get_csv_head_mmap(csv::string_view filename, CSVError& failure) {
            failure.clear();
            const size_t bytes = CSV_HEAD_PREVIEW_SIZE;
            std::error_code error;
            auto mmap = mio::make_mmap_source(std::string(filename), 0, mio::map_entire_file, error);
            if (error) {
                // Native mapping APIs reject zero-length files. Confirm an empty,
                // readable file before treating that failure as ordinary EOF.
                std::ifstream input(std::string(filename), std::ios::binary | std::ios::ate);
                if (input && input.tellg() == std::streampos(0)) return {};
                fail(failure, CSVErrorCode::OpenFailed, make_prefixed_message(ERROR_CANNOT_OPEN_FILE, filename));
                failure.system = error;
                return {};
            }
            const size_t file_size = mmap.size();
            const size_t length = std::min(file_size, bytes);
            return { std::string(mmap.begin(), mmap.begin() + length), file_size };
        }
#endif

        std::string get_csv_head(csv::string_view filename, CSVError& error) {
#if defined(__EMSCRIPTEN__)
            return get_csv_head_stream(filename, error);
#else
            return get_csv_head_mmap(filename, error).first;
#endif
        }
        }

        size_t get_bom_skip(csv::string_view data, bool& utf8_bom, CSVError& error) {
            error.clear();
            utf8_bom = false;

            if (data.size() >= 4) {
                const unsigned char b0 = static_cast<unsigned char>(data[0]);
                const unsigned char b1 = static_cast<unsigned char>(data[1]);
                const unsigned char b2 = static_cast<unsigned char>(data[2]);
                const unsigned char b3 = static_cast<unsigned char>(data[3]);

                if ((b0 == 0xFF && b1 == 0xFE && b2 == 0x00 && b3 == 0x00)
                    || (b0 == 0x00 && b1 == 0x00 && b2 == 0xFE && b3 == 0xFF)) {
                    fail_static(error, CSVErrorCode::UnsupportedEncoding, ERROR_UNSUPPORTED_UTF32);
                    return 0;
                }
            }

            if (data.size() >= 3) {
                const unsigned char b0 = static_cast<unsigned char>(data[0]);
                const unsigned char b1 = static_cast<unsigned char>(data[1]);
                const unsigned char b2 = static_cast<unsigned char>(data[2]);

                if (b0 == 0xEF && b1 == 0xBB && b2 == 0xBF) {
                    utf8_bom = true;
                    return 3;
                }
            }

            if (data.size() >= 2) {
                const unsigned char b0 = static_cast<unsigned char>(data[0]);
                const unsigned char b1 = static_cast<unsigned char>(data[1]);

                if ((b0 == 0xFF && b1 == 0xFE) || (b0 == 0xFE && b1 == 0xFF)) {
                    fail_static(error, CSVErrorCode::UnsupportedEncoding, ERROR_UNSUPPORTED_UTF16);
                    return 0;
                }
            }

            return 0;
        }

        namespace parser {

#ifdef _MSC_VER
#pragma region CSVParserDriverBase
#endif

        CSVParserDriverBase::CSVParserDriverBase(
            const CSVFormat& source_format,
            const ColNamesPtr& col_names
        ) : CSVParserCore<>(source_format, col_names) {}

        bool CSVParserDriverBase::prepare_window(size_t bytes) {
            if (eof_ || error_) return false;
            if (refill_window_) {
                window_ = load_window(window_, parse_orchestrator_->read_window_size(bytes), bytes);
                refill_window_ = false;
            }
            return !error_;
        }

        void CSVParserDriverBase::consume_window(size_t consumed, bool refill) {
            resume_bound_ = false;
            window_.bytes.remove_prefix(consumed);
            window_.offset += consumed;
            if (window_.exhausted && (window_.bytes.empty() || refill)) {
                eof_ = true;
            }
            refill_window_ = refill || window_.bytes.empty();
        }

        void CSVParserDriverBase::next(size_t bytes) {
            const bool retained = !refill_window_;
            if (!prepare_window(bytes)) return;
            const bool retry = retained || window_.head;
            const auto result = parse_orchestrator_->parse_window(
                window_.bytes, window_.owner, window_.offset, bytes, window_.exhausted, output(), error_);
            if (error_) return;
            consume_window(result.complete_prefix_length, true);
            // The reused head or the suffix following a bounded read may be
            // shorter than the requested window. Retry from the incomplete record.
            if (retry && !result.completed_row() && !eof_) next(bytes);
        }

        void CSVParserDriverBase::next_header(size_t bytes, size_t limit) {
            const bool retained = !refill_window_;
            if (!prepare_window(bytes)) return;
            const bool retry = retained || window_.head;
            const auto result = parse_orchestrator_->parse_header(window_, limit, output(), error_);
            if (error_) return;
            const bool refill = limit != 0 && !result.completed_row();
            consume_window(result.complete_prefix_length, refill);
            if (retry && refill && !eof_) next_header(bytes, limit);
        }

        template<class Parse>
        bool CSVParserDriverBase::read_bound_window(size_t bytes, const Parse& parse, bool retain_completed) {
            while (!eof_ && !error_) {
                const bool retained = !refill_window_;
                if (!prepare_window(bytes)) return false;
                const bool retry = retained || window_.head;
                const auto result = parse(window_);
                if (error_) return false;
                const bool produced = result.completed_row();
                // The window owner stays here until the next read, including at EOF.
                consume_window(result.complete_prefix_length, !produced || !retain_completed);
                if (produced) return true;
                if (!retry && !eof_ && result.complete_prefix_length == 0) {
                    fail(error_, CSVErrorCode::RowTooLarge, make_row_larger_than_chunk_message(bytes));
                }
            }
            return false;
        }

        bool CSVParserDriverBase::next_bound(size_t bytes, BoundRowSink& sink) {
            const bool produced = read_bound_window(bytes, [&](const CSVSourceWindow& window) {
                const bool resume = resume_bound_;
                // If the sink throws, retry from the driver's last completed record.
                resume_bound_ = false;
                return parse_orchestrator_->parse_bound(window, sink, resume, error_);
            }, true);
            resume_bound_ = produced && !refill_window_;
            return produced;
        }

#if CSV_ENABLE_THREADS
        void CSVParserDriverBase::next_bound_window(size_t bytes, const ParseBoundWindow& parse) {
            read_bound_window(bytes, [&](const CSVSourceWindow& window) {
                // The driver owns this window until its last queued record has been consumed.
                // Switching bindings can restart at the first unread record, even on a pipe.
                bound_window_ = window.bytes;
                bound_window_offset_ = window.offset;
                return parse_orchestrator_->parse_bound_window(window, bytes, parse, error_);
            }, false);
        }

        csv::string_view CSVParserDriverBase::bound_text(size_t offset, size_t length) const {
            return bound_window_.substr(offset - bound_window_offset_, length);
        }

        void CSVParserDriverBase::resume_at_record(size_t offset) {
            window_.bytes = bound_window_.substr(offset - bound_window_offset_);
            window_.offset = offset;
            eof_ = false;
            refill_window_ = false;
            resume_bound_ = false;
            parse_orchestrator_->reset_with_initial_state({});
        }
#endif

        void CSVParserDriverBase::resolve_format_from_head(const CSVFormat& source_format) {
            auto head = this->get_csv_head();
            if (error_) return;
            // Setters reject empty candidates, but moving a format can leave its
            // source vector empty. Validate that boundary before using resolved access.
            if (source_format.possible_delimiters.empty()) {
                fail_static(error_, CSVErrorCode::InvalidFormat, "At least one delimiter is required.");
                return;
            }

            ResolvedFormat resolved;
            resolved.format = source_format;

            const bool infer_delimiter = source_format.guess_delim();
            const bool infer_header = !source_format.header_explicitly_set_
                && (infer_delimiter || !source_format.col_names_explicitly_set_);
            const bool infer_n_cols = (source_format.get_header() < 0 && source_format.get_col_names().empty());

            if (infer_delimiter || infer_header || infer_n_cols) {
                auto guess_result = guess_format(head, source_format.get_possible_delims(), error_);
                if (error_) return;
                if (infer_delimiter) {
                    if (!resolved.format.try_delimiter(guess_result.delim, error_)) return;
                }

                if (infer_header) {
                    // Inferred header should not clear user-provided column names.
                    resolved.format.header = guess_result.header_row;
                }

                resolved.n_cols = guess_result.n_cols;
            }

            const char delimiter = resolved_delimiter(resolved.format);
            if (resolved.format.no_quote) {
                this->set_parse_flags(
                    make_parse_flags(delimiter),
                    delimiter,
                    delimiter
                );
            }
            else {
                this->set_parse_flags(
                    make_parse_flags(delimiter, resolved.format.quote_char),
                    delimiter,
                    resolved.format.quote_char
                );
            }

            this->format = resolved;
        }
#ifdef _MSC_VER
#pragma endregion
#endif
        }
    }
}
