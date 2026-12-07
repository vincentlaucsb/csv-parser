#pragma once

#include "driver.hpp"

#if !defined(__EMSCRIPTEN__)
namespace csv {
    namespace internals {
        namespace parser {
        /** Parser for memory-mapped files.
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
        class MmapParser : public CSVParserDriverBase {
        public:
            MmapParser(
                csv::string_view filename,
                const CSVFormat& format,
                const ColNamesPtr& col_names = nullptr
            );

            ~MmapParser();

            csv::string_view get_csv_head(size_t) override {
                // head_ was already populated in the constructor.
                return this->head_;
            }

        private:
            CSVSourceWindow load_window(CSVSourceWindow& remainder, size_t budget) override;
            CSVSourceWindow map_window(size_t offset, size_t length, CSVError& error) const;

            std::string filename_;
            std::string head_;
        };
        }
    }
}
#endif
