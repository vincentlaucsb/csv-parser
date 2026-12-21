#include "mmap.hpp"

#if !defined(__EMSCRIPTEN__)
namespace csv {
    namespace internals {
        namespace parser {
        MmapParser::MmapParser(
            csv::string_view filename,
            const CSVFormat& format,
            const ColNamesPtr& col_names
        ) : CSVParserDriverBase(format, col_names), filename_(filename) {
            resolve_format_from_head(format, read_preview(format.get_chunk_size()));
        }

        CSVSourceWindow MmapParser::read_preview(size_t budget) {
            auto head = get_csv_head_mmap(filename_, error_, budget);
            if (error_) return {};
            source_size_ = head.second;
            auto owner = std::make_shared<std::string>(std::move(head.first));
            CSVSourceWindow window;
            window.bytes = *owner;
            window.owner = std::move(owner);
            window.preview = CSVSourceWindow::Preview::File;
            window.exhausted = window.bytes.size() == source_size_;
            return window;
        }

        CSVSourceWindow MmapParser::load_window(CSVSourceWindow& remainder, size_t budget) {
            // Remap from the complete-prefix boundary so fields spanning
            // windows are kept intact (issue #280). Bound views may still retain the old mapping.
            remainder.bytes = {};
            remainder.owner.reset();
            return map_window(remainder.offset, budget, error_);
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
