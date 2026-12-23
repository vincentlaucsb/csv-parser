#pragma once

#include "../parallel/indexed_task_pool.hpp"
#include "../parser/bound_row.hpp"
#include "scanner.hpp"
#include "validator.hpp"

#if CSV_ENABLE_THREADS

namespace csv {
    namespace internals {
        namespace parser {
        template<class Plan, class Record>
        class BoundChunkParser {
        public:
            BoundChunkParser(const ParseFlagMap& flags, const WhitespaceMap& whitespace, const Plan* plan)
                : scanner_(flags, whitespace), plan_(plan) {}

            ParserChunkResult parse_chunk(csv::string_view bytes, const std::shared_ptr<void>& owner,
                std::vector<Record>& output, const ParserChunkOptions& options) {
                output_ = &output;
                auto sink = row_sink();
                ResetSink reset{scanner_.output_policy()};
                const auto source = sink.views ? owner : std::shared_ptr<void>{};
                const auto* sentinels = scanner_.scalar_sentinels();
                if (!plan_->dense || !sentinels)
                    return scanner_.parse_chunk(bytes, source, sink, options);

                // A speculative slice may start inside a field. Establish
                // the first record boundary and keep it for validation.
                auto result = scanner_.parse_prefix(bytes, source, sink, options, 1, false);
                size_t offset = result.complete_prefix_length;
                if (!offset || offset == bytes.size()) return result;
                while (offset < bytes.size()) {
                    const size_t consumed = plan_->read_record(bytes.substr(offset), *sentinels,
                        scanner_.parse_flags(), source, row_);
                    if (!consumed) break;
                    row_.source_offset = options.source_start + offset;
                    output.push_back(std::move(row_));
                    offset += consumed;
                }
                // Prepare even an empty tail so end_feed never sees a stale
                // chunk. Validation uses offsets relative to the full slice.
                const auto tail = scanner_.parse_chunk(bytes.substr(offset), source, sink,
                    ParserChunkOptions({}, options.source_start + offset));
                result.complete_prefix_length = offset + tail.complete_prefix_length;
                result.ending_state = tail.ending_state;
                return result;
            }

            void release_chunk() noexcept {}

            void end_feed() {
                auto sink = row_sink();
                ResetSink reset{scanner_.output_policy()};
                scanner_.set_output(sink);
                scanner_.end_feed();
            }

        private:
            // The scanner outlives each stack-local sink. Drop its pointer
            // before the sink goes out of scope, including on exceptions.
            struct ResetSink {
                BoundOutput& output;
                ~ResetSink() { output.clear_output(); }
            };

            BoundRowSink row_sink() {
                return { plan_->columns, plan_->readers.data(), &row_, row_.backing(), this,
                    [](void* context) {
                        auto& parser = *static_cast<BoundChunkParser*>(context);
                        parser.plan_->begin(parser.row_);
                    },
                    [](void* context, size_t slot, csv::string_view text) {
                        auto& parser = *static_cast<BoundChunkParser*>(context);
                        parser.plan_->field(parser.row_, slot, text);
                    },
                    [](void* context, size_t width, csv::string_view raw, size_t source_offset) {
                        auto& parser = *static_cast<BoundChunkParser*>(context);
                        parser.row_.width = width;
                        parser.row_.source_offset = source_offset;
                        parser.row_.raw_length = raw.size();
                        parser.output_->push_back(std::move(parser.row_));
                    } };
            }

            BoundScanner scanner_;
            const Plan* plan_;
            Record row_;
            std::vector<Record>* output_ = nullptr;
        };
        }

        namespace speculative {
        struct SpeculativeParseChunk {
            size_t sequence_number = 0;
            size_t offset = 0;
            csv::string_view bytes;
            std::shared_ptr<void> owner;
            ChunkSpeculation speculation;
            bool starts_at_record_boundary = false;
        };

        struct ParallelCSVParseResult {
            size_t chunks_processed = 0;
            size_t repair_count = 0;
            size_t complete_prefix_length = 0;
            bool has_pending_suffix = false;
            ParserDFAState ending_state;
            SpeculativeParseDiagnostics diagnostics;
        };

        inline std::vector<SpeculativeParseChunk> make_speculative_parse_chunks(
            csv::string_view data,
            std::shared_ptr<void> owner,
            size_t chunk_size,
            const SpeculativeScanner& scanner,
            size_t base_offset = 0,
            size_t first_sequence_number = 0
        ) {
            std::vector<SpeculativeParseChunk> chunks;
            if (chunk_size == 0) {
                return chunks;
            }

            size_t sequence_number = first_sequence_number;
            for (size_t offset = 0; offset < data.size(); offset += chunk_size) {
                const size_t length = std::min(chunk_size, data.size() - offset);
                const csv::string_view bytes(data.data() + offset, length);
                const bool first_chunk = offset == 0;

                SpeculativeParseChunk chunk;
                chunk.sequence_number = sequence_number;
                chunk.offset = base_offset + offset;
                chunk.bytes = bytes;
                chunk.owner = owner;
                chunk.speculation = scanner.speculate(sequence_number, chunk.offset, bytes);
                chunk.starts_at_record_boundary = first_chunk;

                // The first chunk in a speculative window starts at a known row
                // boundary because source windows must be aligned to incomplete-row
                // starts before the next read.
                if (first_chunk) {
                    chunk.speculation.assumed_start_state = ParserDFAState();
                }

                chunks.push_back(chunk);
                sequence_number++;
            }

            return chunks;
        }

        template<typename Parser, typename Payload, typename Config>
        class ParallelChunkParser {
        public:
            ParallelChunkParser(
                const ParseFlagMap& parse_flags,
                const WhitespaceMap& ws_flags,
                size_t worker_count = 1,
                const Config& config = Config()
            ) : ParallelChunkParser(parse_flags, ws_flags,
                std::make_shared<internals::parallel::IndexedTaskPool>(worker_count == 0 ? 1 : worker_count),
                config) {}

            ParallelChunkParser(
                const ParseFlagMap& parse_flags,
                const WhitespaceMap& ws_flags,
                const std::shared_ptr<internals::parallel::IndexedTaskPool>& task_pool,
                const Config& config
            ) : parse_flags_(parse_flags),
                ws_flags_(ws_flags),
                config_(config),
                task_pool_(task_pool) {
                this->init_worker_parsers();
            }

            ~ParallelChunkParser() {}

            ParallelChunkParser(const ParallelChunkParser&) = delete;
            ParallelChunkParser& operator=(const ParallelChunkParser&) = delete;

            ParsedChunk<Payload> parse_chunk(const SpeculativeParseChunk& chunk) const {
                Parser parser(this->parse_flags_, this->ws_flags_, this->config_);
                return this->parse_chunk_with(parser, chunk);
            }

            template<typename RowSink>
            ParallelCSVParseResult parse_chunks(
                const std::vector<SpeculativeParseChunk>& chunks,
                RowSink& output,
                bool finish = true
            ) {
                ParallelCSVParseResult result;
                result.chunks_processed = chunks.size();
                for (size_t i = 0; i < chunks.size(); ++i) {
                    observe_speculation(result.diagnostics, chunks[i].speculation);
                }

                std::vector<ParsedChunk<Payload>> parsed(chunks.size());
                this->parse_chunks_into(chunks, parsed);

                Parser repair_parser(this->parse_flags_, this->ws_flags_, this->config_);
                SpeculativeParseValidator<RowSink, Parser, Payload> validator(repair_parser, output);
                for (size_t i = 0; i < parsed.size(); ++i) {
                    validator.validate_and_release(std::move(parsed[i]));
                }
                validator.finish(finish);

                result.repair_count = validator.repair_count();
                result.diagnostics.validation_repairs += result.repair_count;
                result.has_pending_suffix = validator.has_pending_suffix();
                result.ending_state = validator.expected_start_state();
                if (!chunks.empty()) {
                    if (validator.has_pending_suffix()) {
                        result.complete_prefix_length = validator.pending_suffix().offset - chunks.front().offset;
                    }
                    else {
                        result.complete_prefix_length =
                            chunks.back().offset + chunks.back().bytes.size() - chunks.front().offset;
                    }
                }
                return result;
            }

        private:
            // Use the existing prefix sample. Bound records include staging
            // metadata and can exceed twice the input even for integers.
            // Raise the cap only if the estimated rows fit within the space
            // a vector growing from the old cap could use during one resize
            // (two input sizes plus three for the replacement).
            static size_t estimated_rows(const SpeculativeParseChunk& chunk) noexcept {
                const auto& sample = chunk.speculation;
                const size_t rows = sample.assumed_start_state.quote_escape
                    ? sample.inside_scan.records_seen : sample.outside_scan.records_seen;
                if (!rows || !sample.prefix_length) return 0;
                const size_t bytes_per_row = std::max(size_t(1), sample.prefix_length / rows);
                using Row = typename Payload::value_type;
                const bool fits = !std::is_same<Row, CSVRow>::value && bytes_per_row >= (sizeof(Row) + 4) / 5;
                const size_t factor = fits ? 5 : 2;
                const size_t max_bytes = std::min(chunk.bytes.size(),
                    (std::numeric_limits<size_t>::max)() / factor) * factor;
                const size_t limit = max_bytes / sizeof(Row);
                const size_t estimate = std::min(limit, chunk.bytes.size() / bytes_per_row);
                return estimate + std::min(estimate / 10, limit - estimate);
            }

            ParsedChunk<Payload> parse_chunk_with(
                Parser& parser,
                const SpeculativeParseChunk& chunk
            ) const {
                auto parsed = parse_and_split_chunk<Payload>(
                    parser,
                    chunk.sequence_number,
                    chunk.bytes,
                    chunk.owner,
                    ParserChunkOptions(chunk.speculation.assumed_start_state, chunk.offset),
                    chunk.starts_at_record_boundary,
                    estimated_rows(chunk)
                );
                parser.release_chunk();
                return parsed;
            }

            void parse_chunks_into(
                const std::vector<SpeculativeParseChunk>& chunks,
                std::vector<ParsedChunk<Payload>>& parsed
            ) {
                if (this->task_pool_->worker_count() > 1 && chunks.size() > 1) {
                    this->parse_chunks_parallel(chunks, parsed);
                    return;
                }

                Parser parser(this->parse_flags_, this->ws_flags_, this->config_);
                for (size_t i = 0; i < chunks.size(); ++i) {
                    parsed[i] = this->parse_chunk_with(parser, chunks[i]);
                }
            }

            void parse_chunks_parallel(
                const std::vector<SpeculativeParseChunk>& chunks,
                std::vector<ParsedChunk<Payload>>& parsed
            ) {
                this->task_pool_->parallel_for(chunks.size(), [this, &chunks, &parsed](
                    size_t worker_index,
                    size_t task_index
                ) {
                    CSV_DEBUG_ASSERT(worker_index < this->worker_parsers_.size());
                    parsed[task_index] = this->parse_chunk_with(
                        this->worker_parsers_[worker_index],
                        chunks[task_index]
                    );
                });
            }

            void init_worker_parsers() {
                const size_t worker_count = this->task_pool_->worker_count();
                if (worker_count <= 1) {
                    return;
                }

                this->worker_parsers_.reserve(worker_count);
                for (size_t i = 0; i < worker_count; ++i) {
                    this->worker_parsers_.push_back(
                        Parser(this->parse_flags_, this->ws_flags_, this->config_)
                    );
                }
            }

            ParseFlagMap parse_flags_;
            WhitespaceMap ws_flags_;
            Config config_;
            std::shared_ptr<internals::parallel::IndexedTaskPool> task_pool_;
            std::vector<Parser> worker_parsers_;
        };

        template<bool EagerClassify = false>
        using ParallelCSVParser = ParallelChunkParser<
            ChunkParserCoreT<EagerClassify>, std::vector<CSVRow>, ColNamesPtr>;

        }
    }
}

#endif
