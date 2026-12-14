#pragma once

#include "../csv_row.hpp"

namespace csv {
    namespace internals {
        namespace data_frame {
            // Read the same decoded, trimmed field bytes without scalar metadata.
            struct RowViewAccessor {
                static inline csv::string_view view(const CSVRow& row, size_t column) {
#if CSV_EXCEPTIONS_ENABLED
                    if (column >= row.size()) throw std::runtime_error(CSV_ERROR_INDEX_OUT_OF_BOUNDS);
#endif
                    return row.get_field(column);
                }
            };
        }
    }
}
