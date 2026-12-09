#pragma once

#include <cstring>

#include "driver.hpp"
#include "orchestrator.hpp"

namespace csv {
    namespace internals {
        namespace parser {
        /** A class for parsing CSV data from any std::istream, including
         *  non-seekable sources such as pipes and decompression filters.
         *
         *  @par Chunk boundary handling
         *  The unconsumed tail of each window is moved to the front before
         *  reading more bytes. Retaining it preserves incomplete records.
         *
         *  @par Format resolution
         *  The constructor reads a head buffer from the stream via get_csv_head()
         *  and passes it to resolve_format_from_head(), which infers the delimiter
         *  and header row when not explicitly set. The first data window
         *  carries forward any unread bytes from the preview.
         */
        template<typename TStream>
        class StreamParser : public CSVParserDriverBase {
        public:
            StreamParser(
                TStream& source,
                const CSVFormat& format,
                const ColNamesPtr& col_names = nullptr
            ) : CSVParserDriverBase(format, col_names),
                source_(source) {
                this->resolve_format_from_head(format);
                if (this->error_) return;
                this->parse_orchestrator_ = make_csv_parse_orchestrator(
                    this->parse_flags_,
                    this->whitespace_flags(),
                    this->format.format,
                    head_.bytes.size(),
                    col_names,
                    true,
                    head_.exhausted
                );
                this->resolve_source_budget();
            }

            StreamParser(
                TStream& source,
                ParseFlagMap parse_flags,
                WhitespaceMap ws_flags
            ) : CSVParserDriverBase(parse_flags, ws_flags),
                source_(source) {
                this->parse_orchestrator_ = make_csv_parse_orchestrator(
                    this->parse_flags_,
                    this->whitespace_flags(),
                    CSVFormat(),
                    0,
                    nullptr,
                    false,
                    false
                );
            }

            ~StreamParser() {}

            csv::string_view get_csv_head(size_t budget) override {
                head_.capacity = std::min(budget, CSV_HEAD_PREVIEW_SIZE);
                head_.owner = allocate_input_buffer(head_.capacity);
                auto* bytes = static_cast<char*>(head_.owner.get());
                const size_t size = read_stream_bytes(source_, bytes, head_.capacity, this->error_);
                head_.bytes = csv::string_view(bytes, size);
                head_.exhausted = source_.eof();
                return head_.bytes;
            }

            void reset_with_initial_state(ParserDFAState state) noexcept {
                if (this->parse_orchestrator_) {
                    this->parse_orchestrator_->reset_with_initial_state(state);
                }
                else {
                    CSVParserDriverBase::reset_with_initial_state(state);
                }
            }

            void reset_with_initial_state(bool starts_in_quoted, bool in_escape = false) noexcept {
                this->reset_with_initial_state(ParserDFAState{ starts_in_quoted, in_escape });
            }

            ParserDFAState ending_state() const noexcept {
                return this->parse_orchestrator_
                    ? this->parse_orchestrator_->ending_state()
                    : CSVParserDriverBase::ending_state();
            }

        private:
            bool load_header_preview(CSVSourceWindow& window) override {
                if (head_.bytes.empty()) return false;
                window = std::move(head_);
                head_ = {};
                return true;
            }

            size_t stream_window_size(size_t budget, size_t offset, size_t tail_size) const noexcept {
                const size_t full_size = std::max(budget, tail_size);
                const size_t threshold = this->format.format.get_speculative_parallel_min_bytes();
                if (budget <= CSV_CHUNK_SIZE_DEFAULT || !this->uses_automatic_source_budget()
                    || offset >= threshold || tail_size >= threshold - offset) {
                    return full_size;
                }

                // Keep demand small on a live stream. When an unfinished record fills
                // the window, grow until it completes or reaches the total budget.
                if (tail_size < CSV_CHUNK_SIZE_DEFAULT) return CSV_CHUNK_SIZE_DEFAULT;
                return tail_size + std::min(full_size - tail_size, tail_size);
            }

            CSVSourceWindow load_window(CSVSourceWindow& remainder, size_t budget) override {
                if (head_.owner) {
                    remainder = std::move(head_);
                    head_ = {};
                }
                if (source_.eof()) {
                    if (source_.bad()) {
                        fail_static(this->error_, CSVErrorCode::ReadFailed, ERROR_STREAM_READ_FAILURE);
                    }
                    remainder.exhausted = true;
                    return remainder;
                }
                CSVSourceWindow window;
                window.offset = remainder.offset;
                const size_t tail_size = remainder.bytes.size();
                const size_t window_size = stream_window_size(budget, window.offset, tail_size);
                if (window_size < budget) window.staged_budget = window_size;
                if (remainder.owner.use_count() == 1 && remainder.capacity >= window_size) {
                    window.owner = remainder.owner;
                    window.capacity = remainder.capacity;
                    auto* data = static_cast<char*>(window.owner.get());
                    if (tail_size != 0 && remainder.bytes.data() != data) {
                        std::memmove(data, remainder.bytes.data(), tail_size);
                    }
                }
                else {
                    // Published CSVRows may keep their input storage. Preserve
                    // their views and carry only the unfinished record forward.
                    window.owner = allocate_input_buffer(window_size);
                    window.capacity = window_size;
                    if (tail_size != 0) {
                        std::memcpy(window.owner.get(), remainder.bytes.data(), tail_size);
                    }
                }

                auto* data = static_cast<char*>(window.owner.get());
                // Keep the carried tail valid if the stream throws before
                // the new window can be returned to the driver.
                window.bytes = csv::string_view(data, tail_size);
                remainder = window;
                size_t size = tail_size;
                while (size < window_size) {
                    const auto request = static_cast<size_t>(std::min<uintmax_t>(window_size - size,
                        (std::numeric_limits<std::streamsize>::max)()));
                    const size_t received = read_stream_bytes(source_, data + size, request, this->error_);
                    size += received;
                    if (received < request) break;
                }
                if (source_.bad()) {
                    fail_static(this->error_, CSVErrorCode::ReadFailed, ERROR_STREAM_READ_FAILURE);
                }
                window.exhausted = source_.eof() || size == 0;
                window.bytes = csv::string_view(data, size);
                return window;
            }

            bool probe_source_eof() override {
                // Probe only after the parser finds no complete record in a
                // full window. A live stream may wait for the next byte here.
                CSV_TRY {
                    source_.peek();
                }
                CSV_CATCH((const std::ios_base::failure&), {
                    if (!source_.eof() || source_.bad()) {
                        fail_static(this->error_, CSVErrorCode::ReadFailed, ERROR_STREAM_READ_FAILURE);
                        return false;
                    }
                })

                if (source_.bad() || (source_.fail() && !source_.eof())) {
                    fail_static(this->error_, CSVErrorCode::ReadFailed, ERROR_STREAM_READ_FAILURE);
                    return false;
                }

                return source_.eof();
            }

            static std::shared_ptr<void> allocate_input_buffer(size_t size) {
                return std::shared_ptr<void>(new char[size], std::default_delete<char[]>());
            }

            CSVSourceWindow head_;
            TStream& source_;
        };
        }
    }
}
