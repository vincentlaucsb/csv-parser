/** @file
 *  @brief Shared exception message templates and throw helpers.
 */

#pragma once

#include <set>
#include <stdexcept>
#include <string>
#include <system_error>

#include "common.hpp"
#include "csv_error.hpp"

namespace csv {
    namespace internals {
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_CANNOT_OPEN_FILE[] = "Cannot open file ";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_FAILED_OPEN_WRITE[] = "Failed to open file for writing: ";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_STREAM_READ_FAILURE[] = "StreamParser read failure";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_UNSUPPORTED_UTF16[] =
            "UTF-16 encoded CSV input is not supported directly. Please transcode to UTF-8 before parsing.";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_UNSUPPORTED_UTF32[] =
            "UTF-32 encoded CSV input is not supported directly. Please transcode to UTF-8 before parsing.";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_ROW_TOO_SHORT[] = "Line too short ";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_ROW_TOO_LONG[] = "Line too long ";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_ROW_LARGER_THAN_CHUNK_PREFIX[] =
            "End of file not reached and no more records parsed. "
            "This likely indicates a CSV row larger than the chunk size of ";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_ROW_LARGER_THAN_CHUNK_SUFFIX[] =
            " bytes. Use CSVFormat::chunk_size() to increase the chunk size.";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_COLUMN_NOT_FOUND[] = "Column not found: ";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_COLUMN_INDEX_OUT_OF_BOUNDS[] = "Column index out of bounds.";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_COLUMN_INDEX_OUT_OF_RANGE[] = "Column index out of range.";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char CSV_ERROR_INDEX_OUT_OF_BOUNDS[] = "Index out of bounds.";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_CANNOT_EDIT_CONST_DF_CELL[] = "Cannot edit a const DataFrame cell.";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_CANNOT_ERASE_CONST_DF_ROW[] = "Cannot erase a const DataFrame row.";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_COLUMN_APPLY_STATE_COUNT[] =
            "column_parallel_apply() requires one state object per column.";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_COLUMN_APPLY_SUBSET_STATE_COUNT[] =
            "column_parallel_apply() subset overload requires one state object per selected column.";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_COLUMN_APPLY_INVALID_INDEX[] =
            "column_parallel_apply() subset overload received an invalid column index.";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_KEY_COLUMN_EMPTY[] = "Key column cannot be empty.";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_KEY_COLUMN_NOT_FOUND[] = "Key column not found: ";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_KEY_COLUMN_VALUE[] = "Error retrieving key column value: ";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_DUPLICATE_KEY[] = "Duplicate key encountered.";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_UNKEYED_DATA_FRAME[] =
            "This DataFrame was created without a key column.";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_KEY_NOT_FOUND[] = "Key not found.";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_CHUNK_PARALLEL_APPLY_ZERO[] =
            "chunk_parallel_apply() requires a non-zero chunk size.";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_READER_NULL_STREAM[] = "CSVReader requires a non-null stream";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_MULTIPLE_DELIMITERS[] =
            "There is more than one possible delimiter.";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_CHUNK_SIZE_FLOOR_PREFIX[] = "Chunk size must be at least ";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_CHUNK_SIZE_FLOOR_MIDDLE[] = " bytes (500KB). Provided: ";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_CHUNK_SIZE_CEILING_PREFIX[] = "Chunk size must fit in uint32_t. Maximum: ";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_CHUNK_SIZE_CEILING_MIDDLE[] = ". Provided: ";
        CSV_INLINE_VARIABLE CONSTEXPR_VALUE_14 char ERROR_CHAR_OVERLAP_PREFIX[] =
            "There should be no overlap between the quote character, "
            "the set of possible delimiters "
            "and the set of whitespace characters. Offending characters: ";

        inline std::string make_prefixed_message(const char* prefix, csv::string_view value) {
            return std::string(prefix) + std::string(value);
        }

        inline std::string make_chunk_size_error(size_t floor, size_t provided) {
            return std::string(ERROR_CHUNK_SIZE_FLOOR_PREFIX)
                + std::to_string(floor)
                + ERROR_CHUNK_SIZE_FLOOR_MIDDLE
                + std::to_string(provided);
        }

        inline std::string make_chunk_size_ceiling_error(size_t ceiling, size_t provided) {
            return std::string(ERROR_CHUNK_SIZE_CEILING_PREFIX)
                + std::to_string(ceiling)
                + ERROR_CHUNK_SIZE_CEILING_MIDDLE
                + std::to_string(provided);
        }

        inline std::string make_row_larger_than_chunk_message(size_t chunk_size) {
            return std::string(ERROR_ROW_LARGER_THAN_CHUNK_PREFIX)
                + std::to_string(chunk_size)
                + ERROR_ROW_LARGER_THAN_CHUNK_SUFFIX;
        }

        inline std::string make_mmap_failure_message(
            const std::string& filename,
            size_t offset,
            size_t length
        ) {
            return "Memory mapping failed during CSV parsing: file='" + filename
                + "' offset=" + std::to_string(offset)
                + " length=" + std::to_string(length);
        }

        inline std::string make_char_overlap_error(const std::set<char>& offenders) {
            std::string err_msg = ERROR_CHAR_OVERLAP_PREFIX;

            size_t i = 0;
            for (std::set<char>::const_iterator it = offenders.begin(); it != offenders.end(); ++it, ++i) {
                err_msg += "'";
                err_msg += *it;
                err_msg += "'";

                if (i + 1 < offenders.size()) {
                    err_msg += ", ";
                }
            }

            err_msg += '.';
            return err_msg;
        }

#if CSV_EXCEPTIONS_ENABLED
        /** Translate explicit library failures while preserving legacy exception categories. */
        inline void throw_error(const CSVError& error) {
            switch (error.code) {
            case CSVErrorCode::None:
                return;
            case CSVErrorCode::MappingFailed:
                throw std::system_error(error.system, std::string(error.context));
            case CSVErrorCode::InvalidArgument:
            case CSVErrorCode::InvalidChunkSize:
                throw std::invalid_argument(std::string(error.context));
            case CSVErrorCode::SizeLimitExceeded:
                throw std::length_error(std::string(error.context));
            default:
                throw std::runtime_error(std::string(error.context));
            }
        }

        // Keep the former inline throw sites transparent to the optimizer.
        // Outlining these helpers changes code generation in field loops.
        [[noreturn]] CSV_FORCE_INLINE void throw_out_of_range(const CSVError& error) {
            throw std::out_of_range(std::string(error.context));
        }

        inline void throw_dataframe_error(const CSVError& error) {
            if (!error) return;
            // Generic row bounds retain their historical runtime_error.
            if (error.code == CSVErrorCode::ColumnNotFound || error.code == CSVErrorCode::KeyNotFound ||
                (error.code == CSVErrorCode::IndexOutOfBounds && error.context != CSV_ERROR_INDEX_OUT_OF_BOUNDS))
                throw_out_of_range(error);
            throw_error(error);
        }

        // Check the error before returning the value. The operation may
        // produce a move-only result or report ordinary EOF without error.
        template<void (*Translate)(const CSVError&) = throw_error, class Operation>
        CSV_FORCE_INLINE auto checked_call(Operation&& operation)
            -> decltype(operation(std::declval<CSVError&>())) {
            CSVError error;
            auto result = operation(error);
            Translate(error);
            return result;
        }

        template<class Operation>
        CSV_FORCE_INLINE auto checked_dataframe(Operation&& operation)
            -> decltype(operation(std::declval<CSVError&>())) {
            return checked_call<throw_dataframe_error>(operation);
        }

        [[noreturn]] inline void throw_failed_open_for_writing(const std::string& filename) {
            throw std::runtime_error(std::string(ERROR_FAILED_OPEN_WRITE) + filename);
        }

        [[noreturn]] inline void throw_null_stream() {
            throw std::invalid_argument(ERROR_READER_NULL_STREAM);
        }

        [[noreturn]] CSV_FORCE_INLINE void throw_conversion_error(CSVConversionError error) {
            throw std::runtime_error(csv_conversion_error_message(error));
        }

        // Physical field bounds use runtime_error. Schema bounds use
        // out_of_range, including full-row map conversion.
        [[noreturn]] CSV_FORCE_INLINE void throw_field_index_out_of_bounds() {
            throw std::runtime_error(CSV_ERROR_INDEX_OUT_OF_BOUNDS);
        }

        [[noreturn]] inline void throw_column_not_found(csv::string_view column) {
            throw std::runtime_error(make_prefixed_message(ERROR_COLUMN_NOT_FOUND, column));
        }

        [[noreturn]] inline void throw_column_index_out_of_bounds() {
            throw std::out_of_range(ERROR_COLUMN_INDEX_OUT_OF_BOUNDS);
        }
#endif
    }
}
