#pragma once

#include "driver.hpp"
#include "orchestrator.hpp"

namespace csv {
    namespace internals {
        namespace parser {
        constexpr size_t CSV_STREAM_WINDOW_SIZE_MAX = 256 * 1024 * 1024;

        /** A class for parsing CSV data from any std::istream, including
         *  non-seekable sources such as pipes and decompression filters.
         *
         *  @par Chunk boundary handling
         *  The unconsumed tail of each window is prepended to the next read.
         *  Retaining the tail avoids seeking and preserves incomplete records.
         *
         *  @par Format resolution
         *  The constructor reads a head buffer from the stream via get_csv_head()
         *  and passes it to resolve_format_from_head(), which infers the delimiter
         *  and header row when not explicitly set. The head bytes are stored in
         *  `head_` so the first window can reuse them.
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
                    0,
                    col_names,
                    true,
                    false
                );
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

            std::string& get_csv_head() override {
                head_ = get_csv_head_stream(this->source_, this->error_);
                return head_;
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
            CSVSourceWindow load_window(const CSVSourceWindow& remainder,
                size_t requested_size, size_t serial_chunk_size) override {
                CSVSourceWindow window;
                window.offset = remainder.offset;
                auto owner = std::make_shared<std::string>();
                auto& chunk = *owner;
                chunk.swap(head_);
                if (!remainder.bytes.empty()) {
                    chunk.assign(remainder.bytes.data(), remainder.bytes.size());
                }

                const size_t window_size = std::min(requested_size,
                    std::max(serial_chunk_size, CSV_STREAM_WINDOW_SIZE_MAX));
                const size_t tail_size = chunk.size();
                const size_t read_size = tail_size < window_size
                    ? window_size - tail_size
                    : serial_chunk_size;
                if (read_size != 0 && !source_.eof() && !read_window_bytes(chunk, read_size)) {
                    return window;
                }
                // EOF can coexist with a bad bit set by the caller.
                if (source_.bad()) {
                    fail_static(this->error_, CSVErrorCode::ReadFailed, ERROR_STREAM_READ_FAILURE);
                    return window;
                }
                window.exhausted = source_.eof() || chunk.empty();
                window.bytes = chunk;
                window.owner = std::move(owner);
                return window;
            }

            bool read_window_bytes(std::string& chunk, size_t read_size) {
#if !CSV_EXCEPTIONS_ENABLED
                if (source_.exceptions() != std::ios::goodbit) {
                    fail_static(this->error_, CSVErrorCode::InvalidArgument,
                        "Explicit CSV reads require a non-throwing stream exception mask.");
                    return false;
                }
#endif
                std::unique_ptr<char[]> buffer(new char[read_size]);
                CSV_TRY {
                    source_.read(buffer.get(), static_cast<std::streamsize>(read_size));
                }
                CSV_CATCH((const std::ios_base::failure&), {
                    if (!source_.eof() || source_.bad()) {
                        fail_static(this->error_, CSVErrorCode::ReadFailed, ERROR_STREAM_READ_FAILURE);
                        return false;
                    }
                })

                const size_t n = static_cast<size_t>(source_.gcount());
                chunk.append(buffer.get(), n);

                // failbit is expected when a read reaches EOF.
                if (source_.fail() && !source_.eof()) {
                    fail_static(this->error_, CSVErrorCode::ReadFailed, ERROR_STREAM_READ_FAILURE);
                    return false;
                }

                return true;
            }

            std::string head_;
            TStream& source_;
        };
        }
    }
}
