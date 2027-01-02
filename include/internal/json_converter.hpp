/** @file
 *  @brief Internal JSON serialization helpers for row-like CSV data.
 */

#pragma once

#include <string>
#include <utility>
#include <vector>

#include "col_names.hpp"
#include "common.hpp"
#include "csv_exceptions.hpp"
#include "data_type.hpp"

namespace csv {
    namespace internals {
        /** Escape sequences for ASCII control characters that must be encoded in JSON. */
        CSV_INLINE_VARIABLE const char* const json_control_escape_sequences[32] = {
            "\\u0000", "\\u0001", "\\u0002", "\\u0003",
            "\\u0004", "\\u0005", "\\u0006", "\\u0007",
            "\\b",     "\\t",     "\\n",     "\\u000b",
            "\\f",     "\\r",     "\\u000e", "\\u000f",
            "\\u0010", "\\u0011", "\\u0012", "\\u0013",
            "\\u0014", "\\u0015", "\\u0016", "\\u0017",
            "\\u0018", "\\u0019", "\\u001a", "\\u001b",
            "\\u001c", "\\u001d", "\\u001e", "\\u001f"
        };

        inline void append_json_escaped(std::string& out, csv::string_view s) {
            size_t start = 0;
            for (size_t i = 0; i < s.size(); ++i) {
                const auto c = static_cast<unsigned char>(s[i]);
                if (c >= 0x20 && c != '"' && c != '\\') continue;

                if (i != start) out.append(s.data() + start, i - start);
                out += c < 0x20 ? json_control_escape_sequences[c] : (c == '"' ? "\\\"" : "\\\\");
                start = i + 1;
            }
            if (start < s.size()) out.append(s.data() + start, s.size() - start);
        }

        inline std::string json_escape_string(csv::string_view s) {
            std::string out;
            append_json_escaped(out, s);
            return out;
        }

        // Keep std::to_string's temporary buffer out of the decimal formatter on MSVC.
#ifdef _MSC_VER
        __declspec(noinline)
#endif
        inline void append_hex_as_decimal(std::string& out, std::int64_t value) {
            out += std::to_string(value);
        }

        /** Keep decimal precision and exponent spelling while fixing CSV-only syntax. */
        inline void append_json_number(std::string& out, csv::string_view number, const CSVFieldScalar& scalar) {
            const bool negative = number.front() == '-';
            if (negative || number.front() == '+') number.remove_prefix(1);
            if (scalar.type <= DataType::CSV_INT64 && number.size() > 1 &&
                (number[1] == 'x' || number[1] == 'X')) {
                append_hex_as_decimal(out, scalar.integer);
                return;
            }

            if (negative) out += '-';
            while (number.size() > 1 && number.front() == '0' && classify_scalar::is_ascii_digit(number[1]))
                number.remove_prefix(1);

            if (number.front() == '.') out += '0';
            for (size_t i = 0; i < number.size(); ++i) {
                out += number[i];
                if (number[i] == '.' &&
                    (i + 1 == number.size() || !classify_scalar::is_ascii_digit(number[i + 1])))
                    out += '0';
            }
        }

        class JsonConverter {
        public:
            explicit JsonConverter(ConstColNamesPtr col_names)
                : col_names_(std::move(col_names)) {
                if (!col_names_) {
                    return;
                }

                const auto& names = col_names_->get_col_names();
                escaped_object_keys_.reserve(names.size());
                for (const auto& name : names) {
                    escaped_object_keys_.push_back('"' + json_escape_string(name) + "\":");
                }
            }

            // Both shapes use the same visible columns. Only objects
            // include keys, which are already escaped in the constructor.
            template<bool Object, typename FieldAt>
            std::string row_to_json(size_t field_count, FieldAt field_at) const {
                const size_t count = (std::min)(field_count, escaped_object_keys_.size());
                std::string out = Object ? "{" : "[";
                for (size_t i = 0; i < count; ++i) {
                    IF_CONSTEXPR (Object) out += escaped_object_keys_[i];
                    append_json_value(out, field_at(i));
                    if (i + 1 < count) {
                        out += ',';
                    }
                }
                out += Object ? '}' : ']';
                return out;
            }

            template<bool Object, typename FieldAt>
            std::string try_row_to_json(size_t field_count, FieldAt field_at,
                const std::vector<std::string>& subset, CSVError& error) const {
                error.clear();
                if (subset.empty()) return row_to_json<Object>(field_count, field_at);
                return write_columns<Object>(field_count, subset, error, [&](std::string& out, size_t index) {
                    append_json_value(out, field_at(index));
                    return true;
                });
            }

            template<bool Object, typename Row>
            std::string try_frame_to_json(const Row& row, const std::vector<std::string>& subset,
                CSVError& error) const {
                error.clear();
                // A projected DataFrame cell must exist even on a short row.
                const size_t count = subset.empty() ? row.size() : escaped_object_keys_.size();
                return write_columns<Object>(count, subset, error, [&](std::string& out, size_t index) {
                    // An edited cell owns the snapshot behind its view.
                    const auto cell = row.try_field(index, error);
                    if (error) return false;
                    append_json_value(out, cell.get_sv());
                    return true;
                });
            }

        private:
            template<bool Object, typename Append>
            std::string write_columns(size_t field_count, const std::vector<std::string>& subset,
                CSVError& error, const Append& append) const {
                const size_t count = subset.empty() ? (std::min)(field_count, escaped_object_keys_.size()) : subset.size();
                std::string out = Object ? "{" : "[";
                for (size_t i = 0; i < count; ++i) {
                    const size_t index = subset.empty() ? i : index_of(subset[i], error);
                    if (error) return {};
                    if (index >= field_count) continue;
                    if (out.size() > 1) out += ',';
                    IF_CONSTEXPR (Object) out += escaped_object_keys_[index];
                    if (!append(out, index)) return {};
                }
                out += Object ? '}' : ']';
                return out;
            }

            void append_json_value(std::string& out, csv::string_view value) const {
                // Use the same trimmed span for classification and number formatting. Strings keep their whitespace.
                const auto span = value.empty() ? classify_scalar::scalar_span{} :
                    classify_scalar::trim_ascii(value.data(), value.data() + value.size());
                CSVFieldScalar scalar;
                scalar.type = span.first == span.last ? DataType::CSV_NULL :
                    classify_scalar::classify_scalar<DataType, false, CSVFieldScalar&>(
                        span.first, span.last, scalar, CSVFieldPolicyPack{});
                if (scalar.type >= DataType::CSV_INT8 && scalar.type <= DataType::CSV_DOUBLE) {
                    append_json_number(out, {span.first, size_t(span.last - span.first)}, scalar);
                } else if (scalar.type == DataType::CSV_BOOL) {
                    out += scalar.boolean ? "true" : "false";
                } else if (scalar.type == DataType::CSV_NULL) {
                    out += "null";
                } else {
                    out += '"';
                    append_json_escaped(out, value);
                    out += '"';
                }
            }

            size_t index_of(const std::string& column, CSVError& error) const {
                const int index = col_names_ ? col_names_->index_of(column) : CSV_NOT_FOUND;
                if (index == CSV_NOT_FOUND) {
                    fail(error, CSVErrorCode::ColumnNotFound,
                        make_prefixed_message(ERROR_COLUMN_NOT_FOUND, column));
                    return 0;
                }

                return static_cast<size_t>(index);
            }

            ConstColNamesPtr col_names_;
            std::vector<std::string> escaped_object_keys_;
        };
    }
}
