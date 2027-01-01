#include "mmap.hpp"
#include "stream.hpp"

#include <cerrno>
#include <fstream>
#include <system_error>

#if !defined(__EMSCRIPTEN__)
namespace csv {
    namespace internals {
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

        MmapSource::MmapSource(csv::string_view filename) : filename_(filename) {}

        CSVSourceWindow MmapSource::read_preview(size_t budget, CSVError& error) {
            auto head = get_csv_head_mmap(filename_, error, budget);
            if (error) return {};
            size_ = head.second;
            auto owner = std::make_shared<std::string>(std::move(head.first));
            CSVSourceWindow window;
            window.bytes = *owner;
            window.owner = std::move(owner);
            window.preview = CSVSourceWindow::Preview::File;
            window.exhausted = window.bytes.size() == size_;
            return window;
        }

        void MmapSource::load_window(CSVSourceWindow& window, size_t budget, size_t, CSVError& failure) {
            // Remap from the last complete record boundary (issue #280).
            // Bound views may still retain the old mapping.
            const size_t offset = window.offset;
            window = {};
            window.offset = offset;
            const size_t remaining = size_ - offset;
            const size_t length = std::min(remaining, budget);
            window.exhausted = length == remaining || length == 0;
            if (length == 0) return;

            std::error_code error;
            auto mmap = mio::make_mmap_source(filename_, offset, length, error);
            if (error) {
                fail(failure, CSVErrorCode::MappingFailed,
                    make_mmap_failure_message(filename_, offset, length));
                failure.system = error;
                return;
            }

            auto owner = std::make_shared<mio::basic_mmap_source<char>>(std::move(mmap));
            window.bytes = csv::string_view(owner->data(), owner->length());
            window.owner = std::move(owner);
        }
    }
}
#endif
