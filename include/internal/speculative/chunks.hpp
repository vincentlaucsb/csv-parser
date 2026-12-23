#pragma once

#include "../parser/core.hpp"

namespace csv {
    namespace internals {
        namespace speculative {
        struct CSVRowFragment {
            CSVRowFragment() = default;
            CSVRowFragment(
                csv::string_view bytes,
                std::shared_ptr<void> owner,
                ParserDFAState initial_state = ParserDFAState(),
                ParserDFAState ending_state = ParserDFAState(),
                size_t offset = 0
            ) : bytes(bytes),
                owner(std::move(owner)),
                initial_state(initial_state),
                ending_state(ending_state),
                offset(offset),
                present(true) {}

            bool empty() const noexcept {
                return !present;
            }

            csv::string_view bytes;
            std::shared_ptr<void> owner;
            ParserDFAState initial_state;
            ParserDFAState ending_state;
            size_t offset = 0;
            bool present = false;
        };

        inline CSVRowFragment concatenate_row_fragments(
            const CSVRowFragment& left,
            const CSVRowFragment& right
        ) {
            if (left.empty()) {
                return right;
            }

            if (right.empty()) {
                return left;
            }

            // A reader's slices share one window. Extend the view when the
            // fragments are adjacent so repairing a row doesn't duplicate input.
            if (left.owner && left.owner == right.owner
                && left.bytes.data() + left.bytes.size() == right.bytes.data()) {
                return CSVRowFragment(
                    csv::string_view(left.bytes.data(), left.bytes.size() + right.bytes.size()),
                    left.owner, left.initial_state, right.ending_state, left.offset
                );
            }

            auto bytes = std::make_shared<std::string>();
            bytes->reserve(left.bytes.size() + right.bytes.size());
            if (!left.bytes.empty()) {
                bytes->append(left.bytes.data(), left.bytes.size());
            }
            if (!right.bytes.empty()) {
                bytes->append(right.bytes.data(), right.bytes.size());
            }

            return CSVRowFragment(
                csv::string_view(*bytes),
                bytes,
                left.initial_state,
                right.ending_state,
                left.offset
            );
        }

        template<typename Payload>
        struct ParsedChunk {
            size_t sequence_number = 0;
            size_t offset = 0;
            csv::string_view chunk;
            std::shared_ptr<void> owner;
            bool starts_at_record_boundary = true;
            ParserChunkResult parse_result;
            CSVRowFragment prefix_fragment;
            Payload complete_rows;
            CSVRowFragment suffix_fragment;
        };

        using ParsedChunkRows = ParsedChunk<std::vector<CSVRow>>;

        // Keep both overloads visible when a module consumer instantiates
        // the split. Custom batches can advance a logical start index.
        template<class Payload>
        inline void discard_first_record(Payload& rows) {
            rows.discard_first_record();
        }

        template<class Row>
        inline void discard_first_record(std::vector<Row>& rows) {
            rows.erase(rows.begin());
        }

        template<typename Payload>
        inline ParsedChunk<Payload> split_parsed_chunk_rows(
            size_t sequence_number,
            csv::string_view chunk,
            std::shared_ptr<void> owner,
            const ParserChunkResult& parse_result,
            Payload parsed_rows,
            bool starts_at_record_boundary,
            size_t chunk_offset = 0
        ) {
            ParsedChunk<Payload> result;
            result.sequence_number = sequence_number;
            result.offset = chunk_offset;
            result.chunk = chunk;
            result.owner = owner;
            result.starts_at_record_boundary = starts_at_record_boundary;
            result.parse_result = parse_result;

            if (!starts_at_record_boundary && !parse_result.initial_state.pending_linefeed) {
                if (parse_result.first_row_raw_end == ParserChunkResult::no_row) {
                    result.prefix_fragment = CSVRowFragment(
                        chunk, owner, parse_result.initial_state, parse_result.ending_state, chunk_offset
                    );
                    return result;
                }

                // A zero-byte prefix can complete a blank record. Retain its
                // terminator so the repair scanner can distinguish it from EOF.
                const size_t prefix_length = std::max(size_t(1), parse_result.first_row_raw_end);
                result.prefix_fragment = CSVRowFragment(
                    chunk.substr(0, prefix_length),
                    owner,
                    parse_result.initial_state,
                    ParserDFAState(),
                    chunk_offset
                );
                discard_first_record(parsed_rows);
            }

            result.complete_rows = std::move(parsed_rows);
            if (parse_result.complete_prefix_length < chunk.size()) {
                result.suffix_fragment = CSVRowFragment(
                    chunk.substr(parse_result.complete_prefix_length),
                    owner,
                    ParserDFAState(),
                    parse_result.ending_state,
                    chunk_offset + parse_result.complete_prefix_length
                );
            }

            return result;
        }

        template<typename Payload = std::vector<CSVRow>, typename Parser>
        inline Payload materialize_row_fragment(
            Parser& parser,
            const CSVRowFragment& fragment
        ) {
            Payload rows;
            if (fragment.empty()) {
                return rows;
            }

            parser.parse_chunk(
                fragment.bytes,
                fragment.owner,
                rows,
                ParserChunkOptions(ParserDFAState(), fragment.offset)
            );
            parser.end_feed();
            return rows;
        }

        template<typename Payload, typename Parser>
        inline ParsedChunk<Payload> parse_and_split_chunk(
            Parser& parser,
            size_t sequence_number,
            csv::string_view bytes,
            const std::shared_ptr<void>& owner,
            const ParserChunkOptions& options,
            bool starts_at_record_boundary,
            size_t record_capacity = 0
        ) {
            Payload records;
            if (record_capacity && record_capacity <= records.max_size()) {
                records.reserve(record_capacity);
            }
            const ParserChunkResult result = parser.parse_chunk(bytes, owner, records, options);
            return split_parsed_chunk_rows(
                sequence_number, bytes, owner, result, std::move(records),
                starts_at_record_boundary, options.source_start
            );
        }

        template<typename Payload, typename Parser>
        inline ParsedChunk<Payload> repair_parsed_chunk_rows(
            Parser& parser,
            const ParsedChunk<Payload>& chunk,
            ParserDFAState corrected_initial_state
        ) {
            return parse_and_split_chunk<Payload>(
                parser,
                chunk.sequence_number,
                chunk.chunk,
                chunk.owner,
                ParserChunkOptions(corrected_initial_state, chunk.offset),
                chunk.starts_at_record_boundary
            );
        }

        template<bool EagerClassify = false>
        using ChunkParserCoreT = CSVParserCore<std::vector<CSVRow>, EagerClassify>;

        using ChunkParserCore = ChunkParserCoreT<false>;
        }
    }
}
