#pragma once

#include <algorithm>
#include <cstring>
#include <istream>
#include <limits>

#include "window.hpp"
#include "../csv_exceptions.hpp"

namespace csv {
    namespace internals {
        template<typename TStream>
        size_t read_stream_bytes(TStream& source, char* destination, size_t size, CSVError& error) {
#if !CSV_EXCEPTIONS_ENABLED
            if (source.exceptions() != std::ios::goodbit) {
                fail_static(error, CSVErrorCode::InvalidArgument,
                    "Explicit CSV reads require a non-throwing stream exception mask.");
                return 0;
            }
#endif
            CSV_TRY {
                source.read(destination, static_cast<std::streamsize>(size));
            }
            CSV_CATCH((const std::ios_base::failure&), {
                if (!source.eof() || source.bad()) {
                    fail_static(error, CSVErrorCode::ReadFailed, ERROR_STREAM_READ_FAILURE);
                    return 0;
                }
            })
            if (source.bad() || (source.fail() && !source.eof())) {
                fail_static(error, CSVErrorCode::ReadFailed, ERROR_STREAM_READ_FAILURE);
                return 0;
            }
            return static_cast<size_t>(source.gcount());
        }

        /** Borrow an input stream, including non-seekable sources such as
         *  pipes and decompression filters. Carry any unread bytes from the
         *  preview or an incomplete record into the next window.
         */
        template<typename TStream>
        class StreamSource final : public Source {
        public:
            explicit StreamSource(TStream& source) : source_(source) {}

            CSVSourceWindow read_preview(size_t budget, CSVError& error) override {
                CSVSourceWindow window;
                window.capacity = std::min(budget, CSV_HEAD_PREVIEW_SIZE);
                window.owner = allocate_input_buffer(window.capacity);
                auto* bytes = static_cast<char*>(window.owner.get());
                const size_t size = read_stream_bytes(source_, bytes, window.capacity, error);
                window.bytes = csv::string_view(bytes, size);
                window.exhausted = source_.eof();
                window.preview = CSVSourceWindow::Preview::Stream;
                if (window.exhausted) size_ = size;
                return window;
            }

            void load_window(CSVSourceWindow& window, size_t budget,
                size_t staging_threshold, CSVError& error) override {
                if (source_.eof()) {
                    if (source_.bad()) {
                        fail_static(error, CSVErrorCode::ReadFailed, ERROR_STREAM_READ_FAILURE);
                    }
                    window.exhausted = true;
                    return;
                }

                const size_t tail_size = window.bytes.size();
                const size_t window_size = stream_window_size(budget, window.offset, tail_size, staging_threshold);
                if (window.owner.use_count() == 1 && window.capacity >= window_size) {
                    auto* data = static_cast<char*>(window.owner.get());
                    if (tail_size != 0 && window.bytes.data() != data) {
                        std::memmove(data, window.bytes.data(), tail_size);
                    }
                }
                else {
                    // Bound string views may still point into the old buffer.
                    // Copy only the unfinished record into the new one.
                    auto buffer = allocate_input_buffer(window_size);
                    if (tail_size != 0) {
                        std::memcpy(buffer.get(), window.bytes.data(), tail_size);
                    }
                    window.owner = std::move(buffer);
                    window.capacity = window_size;
                }

                auto* data = static_cast<char*>(window.owner.get());
                // Keep the carried tail valid if the stream throws during refill.
                window.bytes = csv::string_view(data, tail_size);
                window.preview = CSVSourceWindow::Preview::None;
                window.staged_budget = window_size < budget ? window_size : 0;
                size_t size = tail_size;
                while (size < window_size) {
                    const auto request = static_cast<size_t>(std::min<uintmax_t>(window_size - size,
                        (std::numeric_limits<std::streamsize>::max)()));
                    const size_t received = read_stream_bytes(source_, data + size, request, error);
                    size += received;
                    if (received < request) break;
                }
                if (source_.bad()) {
                    fail_static(error, CSVErrorCode::ReadFailed, ERROR_STREAM_READ_FAILURE);
                }
                window.exhausted = source_.eof() || size == 0;
                window.bytes = csv::string_view(data, size);
            }

            bool probe_eof(CSVError& error) override {
                // Probe only after the parser finds no complete record in a
                // full window. A live stream may wait for the next byte here.
                CSV_TRY {
                    source_.peek();
                }
                CSV_CATCH((const std::ios_base::failure&), {
                    if (!source_.eof() || source_.bad()) {
                        fail_static(error, CSVErrorCode::ReadFailed, ERROR_STREAM_READ_FAILURE);
                        return false;
                    }
                })

                if (source_.bad() || (source_.fail() && !source_.eof())) {
                    fail_static(error, CSVErrorCode::ReadFailed, ERROR_STREAM_READ_FAILURE);
                    return false;
                }

                return source_.eof();
            }

        private:
            static size_t stream_window_size(size_t budget, size_t offset,
                size_t tail_size, size_t threshold) noexcept {
                const size_t full_size = std::max(budget, tail_size);
                if (budget <= CSV_CHUNK_SIZE_DEFAULT || offset >= threshold || tail_size >= threshold - offset) {
                    return full_size;
                }

                // Keep demand small on a live stream. When an unfinished record fills
                // the window, grow until it completes or reaches the total budget.
                if (tail_size < CSV_CHUNK_SIZE_DEFAULT) return CSV_CHUNK_SIZE_DEFAULT;
                return tail_size + std::min(full_size - tail_size, tail_size);
            }

            static std::shared_ptr<void> allocate_input_buffer(size_t size) {
                return std::shared_ptr<void>(new char[size], std::default_delete<char[]>());
            }

            TStream& source_;
        };
    }
}
