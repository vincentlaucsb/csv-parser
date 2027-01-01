/** @file
 *  @brief CSV scalar type classification adapter.
 */

#pragma once

#include <cstdint>

#include "common.hpp"
#include "../external/classify_scalar.hpp"

namespace csv {
    /** Enumerates the different CSV field types recognized by this library. */
    enum class DataType {
        UNKNOWN = classify_scalar::scalar_invalid,
        CSV_NULL = classify_scalar::scalar_null,           /**< Empty string */
        CSV_STRING = classify_scalar::scalar_string,       /**< Non-scalar string */
        CSV_BOOL = classify_scalar::scalar_bool,           /**< Boolean value */
        CSV_INT8 = classify_scalar::scalar_int8,           /**< 8-bit integer */
        CSV_INT16 = classify_scalar::scalar_int16,         /**< 16-bit integer */
        CSV_INT32 = classify_scalar::scalar_int32,         /**< 32-bit integer */
        CSV_INT64 = classify_scalar::scalar_int64,         /**< 64-bit integer */
        CSV_BIGINT = classify_scalar::scalar_bigint,       /**< Integer too large to fit in 64 bits */
        CSV_DOUBLE = classify_scalar::scalar_float,        /**< Floating point value */
        CSV_TIMESTAMP = classify_scalar::scalar_timestamp, /**< Timestamp value */
        scalar_custom_begin = classify_scalar::scalar_custom_begin - 1
    };

    static_assert(DataType::CSV_STRING < DataType::CSV_INT8, "String type should come before numeric types.");
    static_assert(DataType::CSV_INT8 < DataType::CSV_INT64, "Smaller integer types should come before larger integer types.");
    static_assert(DataType::CSV_INT64 < DataType::CSV_DOUBLE, "Integer types should come before floating point value types.");

    namespace internals {
        /** Cached scalar classification and parsed value for one CSV field. */
        struct CSVFieldScalar {
            constexpr CSVFieldScalar() noexcept : floating(0) {}

            DataType type = DataType::UNKNOWN;
            // Both the classifier and custom decimal parser produce double.
            union {
                std::int64_t integer;
                double floating;
                std::uint64_t timestamp;
                bool boolean;
            };

            template<classify_scalar::ScalarKind Kind>
            void set(std::int64_t parsed) noexcept { integer = parsed; }

            template<classify_scalar::ScalarKind Kind>
            void set(double parsed) noexcept { floating = parsed; }

            template<classify_scalar::ScalarKind Kind>
            void set(bool parsed) noexcept { boolean = parsed; }

            template<classify_scalar::ScalarKind Kind>
            void set(std::uint64_t parsed) noexcept { timestamp = parsed; }
        };

        /** True for numbers that fit neither int64_t nor double. DataType has
         *  no name for decimals outside the range of double.
         */
        constexpr bool is_out_of_range(DataType type) noexcept {
            return type == DataType::CSV_BIGINT
                || type == static_cast<DataType>(classify_scalar::scalar_bigfloat);
        }

        using CSVNumericPolicy = classify_scalar::builtin_numeric_policy<'.', false>;
        using CSVFieldPolicyPack = classify_scalar::policy_pack<
            CSVNumericPolicy,
            classify_scalar::builtin_timestamp_policy,
            classify_scalar::builtin_bool_policy>;

        template<class Output, class Policy = CSVFieldPolicyPack>
        inline DataType classify_field_span(csv::string_view in, Output output, Policy policy = {}) noexcept {
            if (in.empty())
                return DataType::CSV_NULL;

            const char* first = in.data();
            return classify_scalar::classify_scalar<DataType, true, Output>(
                first, first + in.size(), output, policy);
        }

        inline CSVFieldScalar classify_field_scalar(csv::string_view in) {
            CSVFieldScalar scalar;
            scalar.type = classify_field_span<CSVFieldScalar&>(in, scalar);
            return scalar;
        }

#ifndef DOXYGEN_SHOULD_SKIP_THIS
        inline DataType data_type(csv::string_view in);
#endif

        /** Classify values using the CSVField scalar policy without materializing parsed output. */
        inline DataType data_type(csv::string_view in) {
            return classify_field_span(in, classify_scalar::classify_only_output());
        }
    }
}
