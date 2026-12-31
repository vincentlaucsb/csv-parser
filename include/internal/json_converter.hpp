/** @file
 *  @brief Internal JSON serialization helpers for row-like CSV data.
 */

#pragma once

#include <cstring>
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

        CSV_INLINE_VARIABLE const char* const json_quote_escape_sequence = "\\\"";
        CSV_INLINE_VARIABLE const char* const json_backslash_escape_sequence = "\\\\";

        CSV_CONST inline const char* json_escape_sequence(unsigned char c) noexcept {
            if (c < 0x20) {
                return json_control_escape_sequences[c];
            }

            if (c == '"') {
                return json_quote_escape_sequence;
            }

            if (c == '\\') {
                return json_backslash_escape_sequence;
            }

            return nullptr;
        }

        inline std::size_t json_extra_space(csv::string_view s) noexcept {
            std::size_t result = 0;

            for (csv::string_view::size_type i = 0; i < s.size(); ++i) {
                const unsigned char c = static_cast<unsigned char>(s[i]);
                const char* escape_sequence = json_escape_sequence(c);
                if (escape_sequence) {
                    result += std::strlen(escape_sequence) - 1;
                }
            }

            return result;
        }

        inline void append_json_escaped(std::string& out, csv::string_view s) noexcept {
            const std::size_t extra = json_extra_space(s);
            if (extra == 0) {
                out.append(s.data(), s.size());
                return;
            }

            const std::size_t original_size = out.size();
            out.resize(original_size + s.size() + extra);
            char* dest = &out[original_size];
            std::size_t pos = 0;

            for (csv::string_view::size_type i = 0; i < s.size(); ++i) {
                const unsigned char c = static_cast<unsigned char>(s[i]);
                const char* escape_sequence = json_escape_sequence(c);
                if (escape_sequence) {
                    const std::size_t escape_length = std::strlen(escape_sequence);
                    std::memcpy(dest + pos, escape_sequence, escape_length);
                    pos += escape_length;
                } else {
                    dest[pos++] = static_cast<char>(c);
                }
            }
        }

        inline std::string json_escape_string(csv::string_view s) noexcept {
            std::string out;
            out.reserve(s.size() + json_extra_space(s));
            append_json_escaped(out, s);
            return out;
        }

        CSV_CONST inline bool is_ascii_space(char c) noexcept {
            return c == ' ' || (c >= '\t' && c <= '\r');
        }

        CSV_CONST inline bool is_ascii_digit(char c) noexcept {
            return c >= '0' && c <= '9';
        }

        /** Append a numeric field as a JSON number.
         *
         *  data_type() accepts surrounding whitespace, a '+' sign, leading zeros,
         *  and a '.' without a digit on one side, none of which JSON allows.
         */
        inline void append_json_number(std::string& out, csv::string_view value) noexcept {
            size_t first = 0;
            size_t last = value.size();
            while (first < last && is_ascii_space(value[first])) {
                ++first;
            }

            while (last > first && is_ascii_space(value[last - 1])) {
                --last;
            }

            if (first < last && (value[first] == '+' || value[first] == '-')) {
                if (value[first] == '-') {
                    out += '-';
                }
                ++first;
            }

            while (first + 1 < last && value[first] == '0' && is_ascii_digit(value[first + 1])) {
                ++first;
            }

            if (first < last && value[first] == '.') {
                out += '0';
            }

            for (size_t i = first; i < last; ++i) {
                out += value[i];
                if (value[i] == '.' && (i + 1 == last || !is_ascii_digit(value[i + 1]))) {
                    out += '0';
                }
            }
        }

        /** JSON has no hexadecimal literal, so write 0x-prefixed integers in decimal. */
        inline bool append_json_hex_integer(std::string& out, csv::string_view value) {
            if (value.find_first_of("xX") == csv::string_view::npos) {
                return false;
            }

            long long parsed = 0;
            if (!classify_scalar::parse_hex(value.data(), value.data() + value.size(), parsed)) {
                return false;
            }

            out += std::to_string(parsed);
            return true;
        }

        /** Append a boolean field as a JSON boolean.
         *
         *  data_type() accepts surrounding whitespace and any casing of
         *  "true" and "false", while JSON only allows the lowercase
         *  literals without quotes.
         */
        inline void append_json_boolean(std::string& out, csv::string_view value) noexcept {
            size_t first = 0;
            while (first < value.size() && is_ascii_space(value[first])) {
                ++first;
            }

            const bool is_true = first < value.size()
                && (value[first] == 't' || value[first] == 'T');
            out += is_true ? "true" : "false";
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
                return subset.empty() ? row_to_json<Object>(field_count, field_at)
                    : row_to_json_subset<Object>(field_count, field_at, subset, error);
            }

        private:
            template<bool Object, typename FieldAt>
            std::string row_to_json_subset(size_t field_count, FieldAt field_at,
                const std::vector<std::string>& subset, CSVError& error) const {

                std::string out = Object ? "{" : "[";
                bool first = true;
                for (const auto& column : subset) {
                    const size_t index = index_of(column, error);
                    if (error) return {};
                    if (index >= field_count) {
                        continue;
                    }

                    if (!first) {
                        out += ',';
                    }

                    IF_CONSTEXPR (Object) out += escaped_object_keys_[index];
                    append_json_value(out, field_at(index));
                    first = false;
                }
                out += Object ? '}' : ']';
                return out;
            }

            void append_json_value(std::string& out, csv::string_view value) const {
                const DataType type = internals::data_type(value);
                if (type >= DataType::CSV_INT8 && type <= DataType::CSV_DOUBLE) {
                    if (type > DataType::CSV_INT64 || !append_json_hex_integer(out, value)) {
                        append_json_number(out, value);
                    }
                } else if (type == DataType::CSV_BOOL) {
                    append_json_boolean(out, value);
                } else if (type == DataType::CSV_NULL) {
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
