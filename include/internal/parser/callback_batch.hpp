#pragma once
#include "driver.hpp"
#include "../speculative/parallel_parser.hpp"

#if CSV_ENABLE_THREADS
namespace csv {
    namespace internals {
        namespace parser {
        struct CallbackRecord {
            std::uint32_t start, length, first, width;
        };

        // One movable owner per slice, including a reconstructed seam.
        // Never store a pointer into the descriptor vectors while filling.
        struct CallbackBatch {
            using value_type = CallbackRecord;
            std::shared_ptr<void> owner;
            csv::string_view input;
            size_t base = 0;
            std::vector<CallbackRecord> rows;
            std::vector<CallbackSpan> fields;
            std::unique_ptr<char[]> decoded;
            size_t used = 0;
            size_t first = 0;
            size_t max_size() const { return rows.max_size(); }
            void reserve(size_t count) { rows.reserve(count); }
        };

        inline void discard_first_record(CallbackBatch& batch) {
            if (!batch.rows.empty()) batch.first = 1;
        }

        struct CallbackQueue : ThreadSafeDeque<CallbackBatch> {
            CallbackQueue() : ThreadSafeDeque<CallbackBatch>(1) {}
            // Only the caller accesses the partially delivered batch.
            // Producers keep appending validated batches to the FIFO.
            CallbackBatch partial;
            bool has_rows() const { return partial.first < partial.rows.size() || !empty(); }

            CallbackBatch take() {
                if (partial.first >= partial.rows.size()) return pop_front();
                CallbackBatch batch;
                std::swap(batch, partial);
                return batch;
            }

            static bool next_offset(void* ptr, size_t& offset) {
                auto& queue = *static_cast<CallbackQueue*>(ptr);
                if (!queue.has_rows()) return false;
                const auto batch = queue.take();
                offset = batch.base + batch.rows[batch.first].start;
                return true;
            }
        };

        inline void csv_append_rows(CallbackQueue& queue, CallbackBatch&& batch) {
            if (batch.first < batch.rows.size()) queue.push_back(std::move(batch));
        }

        struct CallbackOutput {
            using Sink = CallbackBatch;
            Sink* batch = nullptr;
            const ParseFlagMap* flags = nullptr;
            const WhitespaceMap* trim = nullptr;

            void set_output(Sink& target) { batch = &target; }
            void release_chunk() noexcept { batch = nullptr; }
            static CSV_FORCE_INLINE size_t try_scalar(size_t, size_t) noexcept { return 0; }

            void begin_chunk(csv::string_view input, std::shared_ptr<void> owner, size_t base,
                const ParseFlagMap& map, const WhitespaceMap& whitespace, bool trimming,
                const ColNamesPtr& names) {
                batch->input = input;
                batch->owner = std::move(owner);
                batch->base = base;
                flags = &map;
                trim = trimming ? &whitespace : nullptr;
                const size_t width = names && names->size() ? names->size() : 8;
                const size_t cap = input.size() / (sizeof(CallbackSpan) / 2);
                batch->fields.reserve((std::min)(batch->rows.capacity(), cap / width) * width);
            }

            CSV_FORCE_INLINE void push_field(size_t row, size_t, size_t start, size_t length, bool doubled) {
                csv::string_view text(batch->input.data() + row + start, length);
                if (trim) text = get_trimmed(text, *trim);
                if (doubled) {
                    // Disjoint input spans bound the decoded bytes. Allocate
                    // only on the first escape and keep all views stable.
                    if (!batch->decoded) batch->decoded.reset(new char[batch->input.size()]);
                    char* out = batch->decoded.get() + batch->used;
                    const size_t n = compact_doubled_quotes(text, out, *flags);
                    // The budget guard leaves bit 31 for the decoded base.
                    batch->fields.push_back({0x80000000U | static_cast<std::uint32_t>(batch->used),
                        static_cast<std::uint32_t>(n)});
                    batch->used += n;
                }
                else {
                    const auto offset = text.empty() ? 0 : text.data() - batch->input.data();
                    batch->fields.push_back({static_cast<std::uint32_t>(offset),
                        static_cast<std::uint32_t>(text.size())});
                }
            }

            CSV_FORCE_INLINE void end_row(size_t start, size_t end, size_t width) {
                batch->rows.push_back({static_cast<std::uint32_t>(start),
                    static_cast<std::uint32_t>(end - start),
                    static_cast<std::uint32_t>(batch->fields.size() - width),
                    static_cast<std::uint32_t>(width)});
            }
        };

        inline speculative::ParallelCSVParseResult parse_callback_batches(
            const CSVSourceWindow& window, const ParseFlagMap& flags, const WhitespaceMap& ws,
            const std::shared_ptr<parallel::IndexedTaskPool>& pool,
            const std::vector<speculative::SpeculativeParseChunk>& chunks,
            const ColNamesPtr& names, CallbackQueue& queue) {
            using Scanner = CSVScanner<CallbackOutput>;
            if (!chunks.empty()) {
                speculative::ParallelChunkParser<Scanner, CallbackBatch, ColNamesPtr>
                    parser(flags, ws, pool, names);
                return parser.parse_chunks(chunks, queue, window.exhausted);
            }
            Scanner scanner(flags, ws, names);
            CallbackBatch batch;
            const auto parsed = scanner.parse_chunk(window.bytes, window.owner, batch,
                ParserChunkOptions({}, window.offset));
            if (window.exhausted) scanner.end_feed();
            csv_append_rows(queue, std::move(batch));
            speculative::ParallelCSVParseResult result;
            result.complete_prefix_length = window.exhausted ? window.bytes.size() : parsed.complete_prefix_length;
            result.ending_state = parsed.ending_state;
            return result;
        }
        }
    }
}
#endif
