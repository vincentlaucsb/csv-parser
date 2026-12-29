#include <algorithm>

#include "csv_utility.hpp"
#include "data_frame.hpp"

namespace csv {
    namespace internals {
        DataType common_data_type(const std::unordered_map<DataType, size_t>& type_counts) {
            const auto is_number = [](DataType type) {
                return type >= DataType::CSV_INT8 && type <= DataType::CSV_DOUBLE;
            };

            DataType result = DataType::CSV_NULL;
            for (const auto& entry : type_counts) {
                const DataType type = entry.first;
                if (entry.second == 0 || type == DataType::CSV_NULL || type == result) continue;

                if (result == DataType::CSV_NULL) result = type;
                // CSV_BIGINT fields cannot be read as doubles.
                else if ((result == DataType::CSV_BIGINT && type == DataType::CSV_DOUBLE)
                    || (result == DataType::CSV_DOUBLE && type == DataType::CSV_BIGINT)) return DataType::CSV_STRING;
                else if (is_number(result) && is_number(type)) result = (std::max)(result, type);
                else return DataType::CSV_STRING;
            }

            // The classifier also reports floating point values that overflow a
            // double, which have no DataType of their own.
            return is_number(result) || result == DataType::CSV_NULL || result == DataType::CSV_BOOL
                || result == DataType::CSV_TIMESTAMP ? result : DataType::CSV_STRING;
        }
    }

#if CSV_EXCEPTIONS_ENABLED
    std::unordered_map<std::string, DataType> csv_data_types(CSVReader& reader) {
        return internals::checked_dataframe([&](CSVError& error) { return try_csv_data_types(reader, error); });
    }
#endif

    std::unordered_map<std::string, DataType> try_csv_data_types(CSVReader& reader, CSVError& error) {
        error.clear();
        std::unordered_map<std::string, DataType> csv_dtypes;
        const auto col_names = reader.get_col_names();
        std::vector<std::unordered_map<DataType, size_t>> type_counts(col_names.size());
        constexpr size_t TYPE_CHUNK_SIZE = 5000;

        // A task owns one column's count map and error slot. Collect errors only
        // after the executor joins, rather than racing on the caller's error.
        std::vector<CSVError> column_errors(col_names.size());
        auto count_column = [&column_errors](DataFrame<>::column_type column,
            std::unordered_map<DataType, size_t>& counts) {
            CSVError& column_error = column_errors[column.index()];
            for (size_t row_index = 0; row_index < column.size(); ++row_index) {
                const auto value = column.try_get_sv(row_index, column_error);
                if (column_error) return;
                counts[internals::data_type(value)]++;
            }
        };
        DataFrameExecutor executor;
        if (!internals::try_for_each_csv_chunk(reader,
            [&executor, &type_counts, &column_errors, &count_column](DataFrame<>& batch, CSVError& failure) {
                if (!batch.try_column_parallel_apply(executor, type_counts, count_column, failure)) return false;
                for (const auto& column_error : column_errors) {
                    if (column_error) {
                        failure = column_error;
                        return false;
                    }
                }
                return true;
            }, error, TYPE_CHUNK_SIZE)) return {};

        for (size_t i = 0; i < col_names.size(); i++) {
            csv_dtypes[col_names[i]] = internals::common_data_type(type_counts[i]);
        }

        return csv_dtypes;
    }
}
