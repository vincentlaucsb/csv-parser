/** @file
 *  Defines an input iterator for csv::CSVReader
 */

#include "csv_reader.hpp"

namespace csv {
#if CSV_EXCEPTIONS_ENABLED
    CSVReader::iterator CSVReader::begin() {
        return rows().begin();
    }

    CSV_CONST CSVReader::iterator CSVReader::end() const noexcept {
        return {};
    }
#endif
}
