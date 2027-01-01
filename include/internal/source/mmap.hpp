#pragma once

#include "window.hpp"

#if !defined(__EMSCRIPTEN__)
#include "../../external/mio.hpp"

namespace csv {
    namespace internals {
        /** Read the format preview and obtain the total size for the mmap adapter. */
        std::pair<std::string, size_t> get_csv_head_mmap(csv::string_view filename, CSVError& error,
            size_t budget = CSV_HEAD_PREVIEW_SIZE);

        /** Read a file one mapping at a time.
         *
         *  @par Implementation
         *  This class constructs moving windows over a file to avoid
         *  creating massive memory maps which may require more RAM
         *  than the user has available. It contains logic to automatically
         *  re-align each memory map to the beginning of a CSV row.
         *
         *  @par Head buffer
         *  The first window reuses the pre-read head buffer used for format
         *  guessing. Subsequent windows map from the next unread record.
         */
        class MmapSource final : public Source {
        public:
            explicit MmapSource(csv::string_view filename);

            CSVSourceWindow read_preview(size_t budget, CSVError& error) override;
            void load_window(CSVSourceWindow& window, size_t budget,
                size_t staging_threshold, CSVError& error) override;

        private:
            std::string filename_;
        };
    }
}
#endif
