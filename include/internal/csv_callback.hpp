/** @file
 *  @brief Ordered traversal of borrowed CSV rows.
 */
#pragma once
#include "csv_reader.hpp"
#include "parser/callback_batch.hpp"

namespace csv {
    namespace internals {
        template<class T>
        struct is_row_callback_result : std::integral_constant<bool,
            std::is_same<T, void>::value || std::is_same<T, bool>::value ||
            std::is_same<T, CSVError>::value> {};

        template<class Callback>
        class RowVisitor {
            using Result = decltype(std::declval<Callback&>()(std::declval<CSVRowView&>()));
            using Unconditional = typename std::is_void<Result>::type;

        public:
            RowVisitor(CSVReader& reader, Callback& callback) : reader_(reader), callback_(callback) {}

            CSVError run() {
                static_assert(is_row_callback_result<Result>::value,
                    "CSVReader::for_each_row callback must return void, bool or CSVError");
                if (reader_.error_) return reader_.error_;
                // Lookahead or an earlier read may have filled the packed
                // queue. A saved callback queue already owns the next row.
                if (reader_.active_plan_ || !reader_.active_queue_) {
                    CSVRow row;
                    while (!done_ && reader_.read_buffered_row(row)) visit_packed(row);
                    if (done_ || reader_.error_) return reader_.error_;
                }
                auto& source = *reader_.parser;
                if (source.parse_worker_count() > 1) {
#if CSV_ENABLE_THREADS
                    // An extra field can follow a final delimiter. Keep local
                    // descriptor indices and offsets strictly below 2^31.
                    if (reader_._format.get_chunk_size() < (size_t(1) << 31)) visit_borrowed();
                    else
#endif
                    visit_batches();
                }
                else {
                    const parser::ParseDirectWindow parse = [this](csv::string_view bytes, size_t offset,
                        bool exhausted, const ParseFlagMap& flags, const WhitespaceMap& whitespace) {
                        CSVScanner<DirectOutput> scanner(flags, whitespace);
                        return scan(scanner, bytes, offset, exhausted, Unconditional{});
                    };
                    while (!done_ && !source.eof() && !source.error())
                        source.next_direct(parse, !Unconditional::value);
                    if (!done_ && source.error()) reader_.error_ = source.error();
                }
                return reader_.error_;
            }

        private:
#if CSV_ENABLE_THREADS
            struct Join {
                CSVReadScheduler& scheduler;
                ~Join() { scheduler.join(); }
            };

            // A single coordinator owns the source. At most one later window
            // may be in flight, and the caller joins it on every exit.
            void pipeline(parser::CallbackQueue& front, parser::CallbackQueue& back) {
                auto& source = *reader_.parser;
                auto& scheduler = reader_.read_scheduler_;
                Join join{scheduler};
                parser::CallbackQueue* active = &front;
                parser::CallbackQueue* spare = &back;
                // A stopped demand-driven scan may have left an exception
                // behind its last validated batch. Check before run clears it.
                scheduler.rethrow_exception_if_any();
                if (!reader_.source_can_read_more()) return;
                scheduler.run([this, active] { produce_borrowed(*active); });
                for (;;) {
                    scheduler.join();
                    auto failure = scheduler.take_exception();
                    const bool more = !failure && !source.error() && !source.eof();
                    if (more) scheduler.run([this, spare] { produce_borrowed(*spare); });
                    while (!done_ && !reader_.error_ && active->has_rows())
                        consume_borrowed(*active);
                    if (done_ || reader_.error_) return;
                    if (!more) {
#if CSV_EXCEPTIONS_ENABLED
                        if (failure) std::rethrow_exception(failure);
#endif
                        if (source.error()) reader_.error_ = source.error();
                        return;
                    }
                    std::swap(active, spare);
                }
            }

            void consume_borrowed(parser::CallbackQueue& queue) {
                auto batch = queue.take();
                const char* bases[] = {batch.input.data(), batch.decoded.get()};
                for (size_t i = batch.first; i < batch.rows.size(); ++i) {
                    const auto& row = batch.rows[i];
                    ++reader_.physical_record_;
                    if (!reader_.matches_nonempty_width(row.width) &&
                        !reader_.accept_width(row.width, batch.input.substr(row.start, row.length))) {
                        if (reader_.error_) break;
                        continue;
                    }
                    const auto* fields = row.width ? batch.fields.data() + row.first : nullptr;
                    invoke(CSVRowView(fields, bases, reader_.col_names.get(), row.width,
                        batch.base + row.start, row.length), Unconditional{});
                    IF_CONSTEXPR (!Unconditional::value) {
                        if (done_) {
                            if (i + 1 < batch.rows.size()) {
                                batch.first = i + 1;
                                queue.partial = std::move(batch);
                            }
                            break;
                        }
                    }
                }
            }

            void produce_borrowed(parser::CallbackQueue& queue) {
                const parser::ParseBoundWindow parse = [this, &queue](const parser::CSVSourceWindow& window,
                    const ParseFlagMap& flags, const WhitespaceMap& ws,
                    const std::shared_ptr<parallel::IndexedTaskPool>& pool,
                    const std::vector<speculative::SpeculativeParseChunk>& chunks) {
                    return parser::parse_callback_batches(window, flags, ws, pool, chunks, reader_.col_names, queue);
                };
                reader_.parser->next_callback_window(parse);
            }

            void visit_borrowed() {
                using Queue = parser::CallbackQueue;
                auto& saved = reader_.active_queue_;
                if (!saved) {
                    saved = std::make_shared<Queue>();
                    reader_.next_offset_ = Queue::next_offset;
                }
                auto& queue = *static_cast<Queue*>(saved.get());
                // A previous stoppable traversal joined its worker before
                // returning. Drain that window even if the driver is at EOF.
                while (queue.has_rows() && !done_ && !reader_.error_) consume_borrowed(queue);
                if (!done_ && !reader_.error_) {
                    if (Unconditional::value && reader_.parser->callback_prefetch_eligible()) {
                        Queue next;
                        pipeline(queue, next);
                    } else {
                        Join join{reader_.read_scheduler_};
                        const auto request = [this, &queue] { produce_borrowed(queue); };
                        while (!done_ && !reader_.error_ && reader_.ensure_queued_rows(queue, request))
                            consume_borrowed(queue);
                    }
                }
                if (reader_.error_ || !queue.has_rows()) saved.reset();
            }
#endif

            // Borrow packed records in place, after validation and seam repair.
            // Batch detachment happens before calling any user code.
            void visit_batches() {
                while (!done_ && reader_.check_for_rows()) {
                    reader_.drain_reader_batch(*reader_.records, (std::numeric_limits<size_t>::max)(),
                        [](size_t) {}, [this](const CSVRow& row) {
                            if (reader_.accept_ordinary_row(row)) visit_packed(row);
                            return !done_ && !reader_.error_;
                        });
                    // Release the borrowed records before the next detach.
                    // Replacing a populated batch under the queue lock would
                    // destroy all its shared references on the producer's path.
                    if (reader_.records->local().empty()) reader_.records->local().clear();
                }
            }

            CSV_FORCE_INLINE void visit_packed(const CSVRow& row) {
                invoke(CSVRowView(nullptr, &row, reader_.col_names.get(), row.size(),
                    row.byte_offset(), row.raw_length()), Unconditional{});
            }

            CSV_FORCE_INLINE void invoke(CSVRowView row, std::true_type) {
                ++reader_._n_rows;
                callback_(row);
            }
            CSV_FORCE_INLINE void invoke(CSVRowView row, std::false_type) {
                ++reader_._n_rows;
                handle(callback_(row));
            }

            void handle(bool more) { done_ = !more; }
            void handle(CSVError error) {
                if (error) {
                    reader_.error_ = std::move(error);
                    done_ = true;
                }
            }

            // The scanner writes directly to the array seen by the callback.
            // Wider records grow it once per capacity increase, across windows.
            void grow() {
                const size_t next = capacity_ * 2;
                std::unique_ptr<csv::string_view[]> larger(new csv::string_view[next]);
                std::copy_n(fields_, capacity_, larger.get());
                wide_ = std::move(larger);
                fields_ = wide_.get();
                capacity_ = next;
            }

            // Keep earlier fields stable when a later escape needs more room.
            // Disjoint raw fields in a record sum to at most the window size.
            csv::string_view decode(csv::string_view text, size_t window_size, const ParseFlagMap& flags) {
                char* out = scratch_;
                if (used_ + text.size() > sizeof(scratch_)) {
                    if (allocated_ < window_size) {
                        overflow_.reset(new char[window_size]);
                        allocated_ = window_size;
                    }
                    out = overflow_.get();
                }
                out += used_;
                const size_t length = simd::compact_doubled_quotes(text, out, flags);
                used_ += length;
                return csv::string_view(out, length);
            }

            struct DirectOutput {
                using Sink = RowVisitor;
                Sink* sink = nullptr;
                csv::string_view bytes;
                size_t base = 0;
                const ParseFlagMap* flags = nullptr;
                const WhitespaceMap* trim = nullptr;

                void set_output(Sink& target) { sink = &target; }
                void begin_chunk(csv::string_view input, std::shared_ptr<void>, size_t offset,
                    const ParseFlagMap& map, const WhitespaceMap& whitespace, bool trimming, const ColNamesPtr&) {
                    bytes = input;
                    base = offset;
                    flags = &map;
                    trim = trimming ? &whitespace : nullptr;
                    sink->used_ = 0; // Discard any incomplete row on window retry.
                }
                static CSV_FORCE_INLINE size_t try_scalar(size_t, size_t) noexcept { return 0; }

                CSV_FORCE_INLINE void push_field(size_t row, size_t column, size_t start, size_t length, bool doubled) {
                    if (column == sink->capacity_) sink->grow();
                    csv::string_view value(bytes.data() + row + start, length);
                    if (trim) value = get_trimmed(value, *trim);
                    if (doubled) value = sink->decode(value, bytes.size(), *flags);
                    sink->fields_[column] = value;
                }

                CSV_FORCE_INLINE void end_row(size_t start, size_t end, size_t width) {
                    sink->used_ = 0;
                    auto& reader = sink->reader_;
                    if (sink->done_) return;
                    ++reader.physical_record_;
                    if (!reader.matches_nonempty_width(width) &&
                        !reader.accept_width(width, bytes.substr(start, end - start))) {
                        sink->done_ = static_cast<bool>(reader.error_);
                        return;
                    }
                    sink->invoke(CSVRowView(sink->fields_, nullptr, reader.col_names.get(),
                        width, base + start, end - start), Unconditional{});
                }
            };

            ParserChunkResult scan(CSVScanner<DirectOutput>& scanner, csv::string_view bytes,
                size_t offset, bool exhausted, std::true_type) {
                auto result = scanner.parse_chunk(bytes, {}, *this, offset);
                if (exhausted) {
                    scanner.end_feed();
                    result.complete_prefix_length = bytes.size();
                }
                return result;
            }

            // A stoppable callback must be able to finish at a row boundary
            // even when compiler exceptions are disabled.
            ParserChunkResult scan(CSVScanner<DirectOutput>& scanner, csv::string_view bytes,
                size_t offset, bool exhausted, std::false_type) {
                auto result = scanner.parse_prefix(bytes, {}, *this, ParserChunkOptions({}, offset), 1, exhausted);
                while (!done_ && result.complete_prefix_length && result.complete_prefix_length < bytes.size()) {
                    const auto next = scanner.resume_prefix(*this, exhausted);
                    result.ending_state = next.ending_state;
                    if (!next.complete_prefix_length) break;
                    result.complete_prefix_length += next.complete_prefix_length;
                }
                // A stop in the final window still leaves unread records.
                if (exhausted && !done_) result.complete_prefix_length = bytes.size();
                return result;
            }

            CSVReader& reader_;
            Callback& callback_;
            bool done_ = false;
            csv::string_view local_[16];
            csv::string_view* fields_ = local_;
            size_t capacity_ = 16;
            std::unique_ptr<csv::string_view[]> wide_;
            char scratch_[512];
            size_t used_ = 0;
            size_t allocated_ = 0;
            std::unique_ptr<char[]> overflow_;
        };
    }

    template<class Callback>
    CSVError CSVReader::for_each_row(Callback&& callback) {
        CSV_TRY {
            return internals::RowVisitor<Callback>(*this, callback).run();
        }
        CSV_CATCH((...), {
            internals::fail_static(error_, CSVErrorCode::ReadFailed, "Row traversal interrupted by exception.");
            throw;
        })
    }
}
