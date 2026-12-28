#include "driver.hpp"
#include "orchestrator.hpp"

#include <cassert>
#include <cerrno>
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
        std::pair<std::string, size_t> get_csv_head_mmap(
            csv::string_view filename, CSVError& failure, size_t budget) {
            failure.clear();
            errno = 0;
            std::ifstream input(std::string(filename), std::ios::binary | std::ios::ate);
            const std::streamoff length = input ? static_cast<std::streamoff>(input.tellg()) : std::streamoff(-1);
            if (length < 0 || static_cast<uintmax_t>(length) > (std::numeric_limits<size_t>::max)()) {
                const std::error_code system_error = length >= 0
                    ? std::make_error_code(std::errc::value_too_large)
                    : (errno ? std::error_code(errno, std::generic_category())
                             : std::make_error_code(std::errc::io_error));
                fail(failure, CSVErrorCode::OpenFailed, make_prefixed_message(ERROR_CANNOT_OPEN_FILE, filename));
                failure.system = system_error;
                return {};
            }
            const size_t file_size = static_cast<size_t>(length);
            if (file_size == 0 || budget == 0) return { {}, file_size };
            input.seekg(0);
            std::string head(std::min(file_size, std::min(budget, CSV_HEAD_PREVIEW_SIZE)), '\0');
            head.resize(read_stream_bytes(input, &head[0], head.size(), failure));
            return { std::move(head), file_size };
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
                resident_bytes_ = {};
                window_ = load_window(window_, bytes);
                resident_bytes_ = window_.bytes;
                resident_offset_ = window_.offset;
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
            read_window(bytes, [&](const CSVSourceWindow& window, size_t budget) {
                return parse_orchestrator_->parse_window(window, budget, error_);
            }, false);
        }

        void CSVParserDriverBase::next_header(size_t bytes, size_t limit) {
            if (eof_ || error_) return;
            const bool retained = !refill_window_;
            const bool preview = window_.preview == CSVSourceWindow::Preview::Stream;
            if (preview) window_.preview = CSVSourceWindow::Preview::None;
            else if (!prepare_window(bytes)) return;
            const bool short_window = preview || retained || window_.staged_budget != 0;
            const auto result = parse_orchestrator_->parse_header(window_, limit, error_);
            if (error_) return;
            const bool need_more = limit != 0 && !result.completed_row();
            // Fold a partial stream preview into the requested data window so
            // speculation sees its full budget. A file preview ending inside
            // a record retries from the record boundary (issue #337).
            consume_window(result.complete_prefix_length, need_more || (preview && !window_.exhausted));
            if (need_more && retry_incomplete_window(bytes, short_window, result.complete_prefix_length)) {
                next_header(bytes, limit);
            }
        }

        CSVRow CSVParserDriverBase::pop_header_row() {
            auto row = parse_orchestrator_->pop_header();
            // Blank preamble rows affect the header index but were never counted.
            if (guessed_sample_.rows && row.size()) --guessed_sample_.rows;
            return row;
        }

        size_t CSVParserDriverBase::record_capacity_hint(size_t record_size, bool native) const {
            // Reuse the unread file preview after header processing. Don't rescan
            // an entire small file or request additional bytes from a stream.
            if (window_.preview != CSVSourceWindow::Preview::File || window_.exhausted ||
                window_.bytes.empty() || window_.offset >= source_size_) return 0;
            auto sample = guessed_sample_;
            if (sample.bytes) {
                if (sample.bytes <= window_.offset) return 0;
                sample.bytes -= window_.offset;
            } else {
                const auto preview = window_.bytes.substr(0, 64 * 1024);
                sample = scan_row_widths(preview, parse_flags_, whitespace_flags(), false, [](size_t) {});
            }
            // Ignore a partial final record and avoid extrapolating from very few rows.
            if (sample.rows < 64) return 0;
            // Reserve the full estimate for native records up to twice the
            // input size. For larger expansions keep the original cap. A
            // larger partial reserve can make the last reallocation costlier.
            const size_t mean = sample.bytes / sample.rows;
            const bool fits = native && mean >= record_size / 2 + record_size % 2;
            return (source_size_ - window_.offset) / (fits ? mean : (std::max)(record_size, mean));
        }

        bool CSVParserDriverBase::retry_incomplete_window(size_t budget, bool short_window, size_t consumed) {
            if (eof_ || error_) return false;
            // Retry from the record boundary after a preview, a retained
            // suffix, or a skipped BOM or linefeed reduced the available space.
            if (short_window || consumed != 0) return true;
            if (probe_source_eof()) {
                window_.exhausted = true;
                refill_window_ = false;
                return true;
            }
            if (!error_) fail(error_, CSVErrorCode::RowTooLarge, make_row_larger_than_chunk_message(budget));
            return false;
        }

        template<class Parse>
        bool CSVParserDriverBase::read_window(size_t bytes, const Parse& parse, bool retain_completed) {
            const size_t budget = format.format.get_chunk_size();
            // Increase a repeated short request to leave room for the unfinished record.
            if (refill_window_ && bytes < budget && window_.bytes.size() >= bytes) bytes = budget;
            while (!eof_ && !error_) {
                const bool retained = !refill_window_;
                if (!prepare_window(bytes)) return false;
                const bool short_window = retained || window_.staged_budget != 0;
                const auto result = parse(window_, bytes);
                if (error_) return false;
                const bool produced = result.completed_row();
                consume_window(result.complete_prefix_length, !produced || !retain_completed);
                if (produced) return true;
                if (!short_window && bytes < budget && result.complete_prefix_length == 0) return false;
                if (!retry_incomplete_window(bytes, short_window, result.complete_prefix_length)) return false;
            }
            return false;
        }

        void CSVParserDriverBase::next_direct(const ParseDirectWindow& parse, bool retain_suffix) {
            read_window(format.format.get_chunk_size(), [&](const CSVSourceWindow& window, size_t) {
                return parse_orchestrator_->parse_direct(window, parse, error_);
            }, retain_suffix);
        }

        bool CSVParserDriverBase::next_bound(size_t bytes, BoundRowSink& sink) {
            const bool produced = read_window(bytes, [&](const CSVSourceWindow& window, size_t) {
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
            read_window(bytes, [&](const CSVSourceWindow& window, size_t budget) {
                return parse_orchestrator_->parse_bound_window(window, budget, parse, error_);
            }, false);
        }
#endif

        csv::string_view CSVParserDriverBase::resident_text(size_t offset) const noexcept {
            const size_t index = offset - resident_offset_;
            const bool in_window = offset >= resident_offset_ && index < resident_bytes_.size();
            assert(in_window);
            return in_window ? resident_bytes_.substr(index) : csv::string_view{};
        }

#if CSV_ENABLE_THREADS
        void CSVParserDriverBase::resume_at_record(size_t offset) {
            const auto text = resident_text(offset);
            if (text.empty()) {
                fail_static(error_, CSVErrorCode::ReadFailed, ERROR_STREAM_READ_FAILURE);
                return;
            }
            window_.bytes = text;
            window_.offset = offset;
            refill_window_ = false;
            error_.clear();
            eof_ = false;
            resume_bound_ = false;
            parse_orchestrator_->reset_with_initial_state({});
        }
#endif

        void CSVParserDriverBase::resolve_format_from_head(const CSVFormat& source_format,
            CSVSourceWindow&& preview) {
            if (error_) return;
            window_ = std::move(preview);
            resident_bytes_ = window_.bytes;
            // A partial stream preview is enough for header inference. Direct
            // data reads must still fill the requested window before parsing.
            const bool unknown_size = window_.preview == CSVSourceWindow::Preview::Stream && !window_.exhausted;
            refill_window_ = unknown_size;
            // Setters reject empty candidates, but moving a format can leave its
            // source vector empty. Validate that boundary before using resolved access.
            if (source_format.possible_delimiters.empty()) {
                fail_static(error_, CSVErrorCode::InvalidFormat, "At least one delimiter is required.");
                return;
            }

            auto& resolved = format;
            resolved.format = source_format;

            const bool infer_delimiter = source_format.guess_delim();
            const bool infer_header = !source_format.header_explicitly_set_
                && (infer_delimiter || !source_format.col_names_explicitly_set_);
            const bool infer_n_cols = (source_format.get_header() < 0 && source_format.get_col_names().empty());

            if (infer_delimiter || infer_header || infer_n_cols) {
                // Delimiter scoring uses default quoting and no trimming. Custom
                // dialects need a sample with the reader's actual parse flags.
                const bool reuse = source_format.is_quoting_enabled() && source_format.quote_char == '"'
                    && source_format.trim_chars.empty();
                auto guess_result = guess_format(window_.bytes, source_format.get_possible_delims(), error_,
                    reuse ? &guessed_sample_ : nullptr);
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

            parse_orchestrator_ = make_csv_parse_orchestrator({
                parse_flags_, whitespace_flags(), resolved.format, col_names_, source_size_, !unknown_size
            });
            const size_t workers = parse_worker_count();
            // An exhausted preview still contains unparsed rows, but a single
            // worker can consume them without a coordinator or more source I/O.
            resolved.background = source_format.is_threading_enabled() && (!window_.exhausted || workers > 1);
            if (uses_automatic_source_budget()) {
                resolved.format._chunk_size = workers > CSV_CHUNK_SIZE_MAX / CSV_CHUNK_SIZE_DEFAULT
                    ? CSV_CHUNK_SIZE_MAX : workers * CSV_CHUNK_SIZE_DEFAULT;
            }
        }
#ifdef _MSC_VER
#pragma endregion
#endif
        }
    }
}
