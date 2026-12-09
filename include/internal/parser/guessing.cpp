#include "driver.hpp"

#include <unordered_map>
#include <vector>

namespace csv {
    namespace internals {
        namespace parser {
        GuessScore calculate_score(csv::string_view head, const CSVFormat& format) {
            const char delimiter = resolved_delimiter(format);
            const auto parse_flags = format.is_quoting_enabled()
                ? make_parse_flags(delimiter, format.get_quote_char())
                : make_parse_flags(delimiter);
            const auto ws_flags = make_ws_flags(format.get_trim_chars());
            // Keep the original hash-table insertion order for equal-score widths.
            std::unordered_map<size_t, std::pair<size_t, size_t>> counts = {{0, {0, 0}}};
            size_t row_index = 0;
            size_t first_row_length = 0;
            auto count_width = [&](size_t width) {
                if (row_index == 0) first_row_length = width;
                if (width) {
                    auto& frequency = counts[width];
                    if (frequency.first++ == 0) frequency.second = row_index;
                }
                ++row_index; // Blank rows also count toward the header's physical index.
            };
            // Guessing uses the same record sink as a binding with no selected fields.
            const std::vector<size_t> no_columns;
            BoundRowSink sink{no_columns, &count_width, [](void*) {},
                [](void*, size_t, csv::string_view) {},
                [](void* counter, size_t width, csv::string_view, size_t) {
                    (*static_cast<decltype(count_width)*>(counter))(width);
                }};
            BoundScanner parser(parse_flags, ws_flags);
            parser.parse_chunk(head, {}, sink);
            parser.end_feed();

            double final_score = 0;
            size_t header_row = 0;
            size_t mode_row_length = 0;

            // Choose the row-length group with the largest width * frequency score.
            for (const auto& pair : counts) {
                const size_t row_size = pair.first;
                const size_t row_count = pair.second.first;
                const double score = (double)(row_size * row_count);
                if (score > final_score) {
                    final_score = score;
                    mode_row_length = row_size;
                    header_row = pair.second.second;
                }
            }

            // Prefer the first row as header when it is at least as wide as the winning group.
            if (first_row_length >= mode_row_length && first_row_length > 0) {
                header_row = 0;
            }

            return { header_row, mode_row_length, final_score };
        }

        CSVGuessResult guess_format(csv::string_view head, const std::vector<char>& delims, CSVError& error) {
            error.clear();
            if (delims.empty()) {
                fail_static(error, CSVErrorCode::InvalidFormat, "At least one delimiter is required.");
                return {',', 0, 0};
            }
            /** Score each row-length group for every candidate delimiter.
             *  The highest score (row_length * count) wins, even if that
             *  row length is not the most frequent.
             *
             *  Header detection: If the first row is at least as wide as the
             *  winning group, use row 0. Otherwise use that group's first row.
             */
            // The parser core does not handle BOMs, so strip one here (once, not
            // per candidate). This also rejects UTF-16/UTF-32 before guessing
            // scores mis-decoded bytes.
            bool utf8_bom = false;
            const size_t bom_skip = get_bom_skip(head, utf8_bom, error);
            if (error) return {',', 0, 0};
            head = head.substr(bom_skip);

            CSVFormat format;
            size_t max_score = 0;
            size_t header = 0;
            size_t n_cols = 0;
            char current_delim = delims[0];

            for (char cand_delim : delims) {
                if (!format.try_delimiter(cand_delim, error)) return {',', 0, 0};
                auto result = calculate_score(head, format);

                if ((size_t)result.score > max_score) {
                    max_score = (size_t)result.score;
                    current_delim = cand_delim;
                    header = result.header;
                    n_cols = result.mode_row_length;
                }
            }

            return { current_delim, (int)header, n_cols };
        }
        }
    }
}
