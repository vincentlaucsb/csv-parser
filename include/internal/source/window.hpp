#pragma once

#include <memory>

#include "../common.hpp"
#include "../csv_error.hpp"

namespace csv {
    namespace internals {
        struct CSVSourceWindow {
            csv::string_view bytes;
            std::shared_ptr<void> owner;
            size_t offset = 0;
            size_t capacity = 0; // Stream buffer capacity, including any consumed prefix.
            size_t staged_budget = 0; // A provisional physical window below the stream's threshold.
            bool exhausted = false;
            enum class Preview { None, File, Stream };
            Preview preview = Preview::None;
        };

        class Source {
        public:
            virtual ~Source() = default;

            // The preview establishes the size for files and exhausted streams.
            size_t size() const noexcept { return size_; }

            virtual CSVSourceWindow read_preview(size_t budget, CSVError& error) = 0;
            virtual void load_window(CSVSourceWindow& window, size_t budget,
                size_t staging_threshold, CSVError& error) = 0;

            // A stream can reach its byte limit before its EOF flag is set.
            virtual bool probe_eof(CSVError&) { return false; }

        protected:
            size_t size_ = 0;
        };
    }
}
