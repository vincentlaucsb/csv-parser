#include "mmap.hpp"
#include "orchestrator.hpp"

#if !defined(__EMSCRIPTEN__)
namespace csv {
    namespace internals {
        namespace parser {
        MmapParser::MmapParser(
            csv::string_view filename,
            const CSVFormat& format,
            const ColNamesPtr& col_names
        ) : CSVParserDriverBase(format, col_names) {
            this->filename_ = std::string(filename);
            auto head_and_size = get_csv_head_mmap(filename, error_, format.get_chunk_size());
            if (error_) return;
            this->head_ = std::move(head_and_size.first);
            this->source_size_ = head_and_size.second;
            this->resolve_format_from_head(format);
            if (error_) return;

            this->parse_orchestrator_ = make_csv_parse_orchestrator(
                this->parse_flags_,
                this->whitespace_flags(),
                format,
                this->source_size_,
                col_names,
                true
            );
            this->resolve_source_budget();
        }

        MmapParser::~MmapParser() = default;

        CSVSourceWindow MmapParser::load_window(CSVSourceWindow& remainder, size_t budget) {
            CSVSourceWindow window;
            window.offset = remainder.offset;

            // The head is capped at 500KB. If it ends mid-record, the driver
            // retries from the record boundary in a full window (issue #337).
            if (!head_.empty()) {
                auto owner = std::make_shared<std::string>();
                owner->swap(head_);
                window.bytes = *owner;
                window.owner = std::move(owner);
                window.head = true;
                window.exhausted = window.bytes.size() == source_size_;
                return window;
            }

            // Remap from the complete-prefix boundary so fields spanning
            // windows are kept intact (issue #280). The old mapping is needed
            // only by rows already handed to the caller.
            remainder.bytes = {};
            remainder.owner.reset();
            return map_window(window.offset, budget, error_);
        }

        CSVSourceWindow MmapParser::map_window(size_t offset, size_t requested_size, CSVError& failure) const {
            CSVSourceWindow window;
            window.offset = offset;
            const size_t remaining = source_size_ - offset;
            const size_t length = std::min(remaining, requested_size);
            window.exhausted = length == remaining || length == 0;
            if (length == 0) return window;

            std::error_code error;
            auto mmap = mio::make_mmap_source(filename_, offset, length, error);
            if (error) {
                fail(failure, CSVErrorCode::MappingFailed,
                    make_mmap_failure_message(filename_, offset, length));
                failure.system = error;
                return window;
            }

            auto owner = std::make_shared<mio::basic_mmap_source<char>>(std::move(mmap));
            window.bytes = csv::string_view(owner->data(), owner->length());
            window.owner = std::move(owner);
            return window;
        }

        }
    }
}
#endif
