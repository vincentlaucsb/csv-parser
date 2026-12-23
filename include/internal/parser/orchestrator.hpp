#pragma once

#include "driver.hpp"
#include "../speculative/parallel_parser.hpp"

namespace csv {
    namespace internals {
        namespace parser {
        template<bool EagerClassify = false>
        class CSVParseOrchestrator : public ICSVParseOrchestrator {
        public:
            CSVParseOrchestrator(
                const ParseFlagMap& parse_flags,
                const WhitespaceMap& ws_flags,
                const CSVFormat& format,
                size_t source_size,
                const ColNamesPtr& col_names = nullptr,
                bool enable_speculative_parallel = true,
                bool source_size_known = true
            )
                : serial_parser_(parse_flags, ws_flags, col_names),
                  parse_flags_(parse_flags), ws_flags_(ws_flags)
#if CSV_ENABLE_THREADS
                  , col_names_(col_names), scanner_(parse_flags)
#endif
            {
#if CSV_ENABLE_THREADS
                size_t n_threads = 1;
                if (format.is_threading_enabled()
                    && enable_speculative_parallel
                    && (!source_size_known || source_size >= format.get_speculative_parallel_min_bytes())) {
                    n_threads = format.get_speculative_parallel_threads();
                    if (n_threads == 0) {
                        const unsigned int hardware_threads = std::thread::hardware_concurrency();
                        n_threads = hardware_threads == 0 ? 2 : static_cast<size_t>(hardware_threads);
                    }
                }

                minimum_source_extent_ = source_size_known ? 0 : format.get_speculative_parallel_min_bytes();
                this->worker_count_ = n_threads == 0 ? 1 : n_threads;
                this->use_speculative_parallel_ = format.is_threading_enabled()
                    && enable_speculative_parallel
                    && this->worker_count_ > 1
                    && (!source_size_known || format.should_use_speculative_parallel(
                        source_size,
                        this->worker_count_
                    ));
#else
                (void)format;
                (void)source_size;
                (void)enable_speculative_parallel;
                (void)source_size_known;
#endif
            }

            size_t worker_count() const noexcept override {
#if CSV_ENABLE_THREADS
                return this->use_speculative_parallel_ ? this->worker_count_ : 1;
#else
                return 1;
#endif
            }

            SpeculativeParseDiagnostics diagnostics() const noexcept override {
#if CSV_ENABLE_THREADS
                std::lock_guard<std::mutex> lock(diagnostics_mutex_);
#endif
                return this->speculative_diagnostics_;
            }

            bool utf8_bom() const noexcept override {
                return this->utf8_bom_;
            }

            void set_output(RowCollection& output) override {
#if CSV_ENABLE_THREADS
                local_parser_.reset();
#endif
                serial_parser_.set_output(output);
            }

#if CSV_ENABLE_THREADS
            void set_output(SingleThreadDeque<CSVRow>& output) override {
                local_parser_.reset(new LocalParser(parse_flags_, ws_flags_, col_names_));
                local_parser_->set_output(output);
            }
#endif

            CSVRow pop_header() override {
#if CSV_ENABLE_THREADS
                if (local_parser_) return local_parser_->output().pop_front();
#endif
                return serial_parser_.output().pop_front();
            }

            void reset_with_initial_state(ParserDFAState state) noexcept override {
                pending_linefeed_ = false;
#if CSV_ENABLE_THREADS
                if (local_parser_) local_parser_->reset_with_initial_state(state);
#endif
                serial_parser_.reset_with_initial_state(state);
            }

            ParserDFAState ending_state() const noexcept override {
#if CSV_ENABLE_THREADS
                if (local_parser_) return local_parser_->ending_state();
#endif
                return serial_parser_.ending_state();
            }

            CSVParseWindowResult parse_window(
                const CSVSourceWindow& window, size_t budget, CSVError& error
            ) override {
                const size_t skip = scan_window_prefix(window.bytes, error);
                if (error) return {};
#if CSV_ENABLE_THREADS
                const auto chunk = window.bytes.substr(skip);
                const size_t base_offset = window.offset + skip;
                const size_t slice = speculative_slice_size(window, budget);
                if (chunk.size() > slice) {
                    if (!speculative_parser_) {
                        speculative_parser_.reset(new speculative::ParallelCSVParser<EagerClassify>(
                            parse_flags_, ws_flags_, task_pool(), col_names_));
                    }
                    const auto consumed = parse_speculative_window(*speculative_parser_, chunk,
                        window.owner, base_offset, slice, window.exhausted, serial_parser_.output());
                    return window_result(consumed, skip);
                }
#else
                (void)budget;
#endif
                return parse_rows(window, skip, 0);
            }

            CSVParseWindowResult parse_direct(const CSVSourceWindow& window,
                const ParseDirectWindow& parse, CSVError& error) override {
                const auto skip = scan_window_prefix(window.bytes, error);
                if (error) return {};
                const auto input = window.bytes.substr(skip);
                const auto result = parse(input, window.offset + skip, window.exhausted, parse_flags_, ws_flags_);
                note_linefeed(result, input.size());
                return window_result(result.complete_prefix_length, skip);
            }

            CSVParseWindowResult parse_header(const CSVSourceWindow& window, size_t limit,
                CSVError& error) override {
                const size_t skip = scan_window_prefix(window.bytes, error);
                if (error || limit == 0) return window_result(0, skip);
                return parse_rows(window, skip, limit);
            }

            CSVParseWindowResult parse_bound(const CSVSourceWindow& window,
                BoundRowSink& sink, bool resume, CSVError& error) override {
                if (resume) {
                    if (sink.views) bound_scanner_->output_policy().resume_views(window.owner);
                    const auto result = bound_scanner_->resume_prefix(sink, window.exhausted);
                    note_linefeed(result, window.bytes.size());
                    return window_result(result.complete_prefix_length, 0);
                }
                if (!bound_scanner_) bound_scanner_.reset(new BoundScanner(parse_flags_, ws_flags_));
#if CSV_EXCEPTIONS_ENABLED
                const bool checked_bom = bom_scanned_;
                const bool pending_linefeed = pending_linefeed_;
#endif
                const size_t skip = scan_window_prefix(window.bytes, error);
                if (error) return {};
                const auto chunk = window.bytes.substr(skip);
                CSV_TRY {
                    const auto result = bound_scanner_->parse_prefix(chunk,
                        sink.views ? window.owner : std::shared_ptr<void>{}, sink,
                        ParserChunkOptions({}, window.offset + skip), 1, window.exhausted);
                    note_linefeed(result, chunk.size());
                    return window_result(result.complete_prefix_length, skip);
                }
                CSV_CATCH((...), {
                    // The driver did not advance past the BOM or split CRLF.
                    bom_scanned_ = checked_bom;
                    pending_linefeed_ = pending_linefeed;
                    throw;
                })
            }

#if CSV_ENABLE_THREADS
            CSVParseWindowResult parse_bound_window(const CSVSourceWindow& window, size_t budget,
                const ParseBoundWindow& parse, CSVError& error) override {
                const size_t skip = scan_window_prefix(window.bytes, error);
                if (error) return {};
                auto input = window;
                input.bytes.remove_prefix(skip);
                input.offset += skip;
                const size_t slice = speculative_slice_size(window, budget);
                if (input.bytes.size() > slice) {
                    const auto chunks = speculative::make_speculative_parse_chunks(
                        input.bytes, input.owner, slice, scanner_, input.offset);
                    const auto result = parse(input, parse_flags_, ws_flags_, task_pool(), chunks);
                    return window_result(finish_speculative_window(result, input.bytes.size()), skip);
                }
                const auto result = parse(input, parse_flags_, ws_flags_, {}, {});
                return window_result(finish_speculative_window(result, input.bytes.size()), skip);
            }
#endif
        private:
            CSVParseWindowResult parse_rows(const CSVSourceWindow& window, size_t skip, size_t limit) {
#if CSV_ENABLE_THREADS
                if (local_parser_) return parse_rows(*local_parser_, window, skip, limit);
#endif
                return parse_rows(serial_parser_, window, skip, limit);
            }

            template<class Parser>
            CSVParseWindowResult parse_rows(Parser& parser, const CSVSourceWindow& window,
                size_t skip, size_t limit) {
                const auto chunk = window.bytes.substr(skip);
                const auto offset = window.offset + skip;
                const auto result = limit
                    ? parser.parse_prefix(chunk, window.owner, parser.output(),
                        ParserChunkOptions({}, offset), limit, window.exhausted)
                    : parser.parse_chunk(chunk, window.owner, parser.output(), offset);
                note_linefeed(result, chunk.size());
                size_t consumed = result.complete_prefix_length;
                if (!limit && window.exhausted) {
                    parser.end_feed();
                    consumed = chunk.size();
                }
                // Published rows retain their data independently.
                parser.release_chunk();
                return window_result(consumed, skip);
            }

            // Source offsets include the BOM and the LF of a CRLF split
            // across windows. Neither byte sequence belongs to a record.
            size_t scan_window_prefix(csv::string_view chunk, CSVError& error) {
                if (!bom_scanned_) {
                    const size_t skip = get_bom_skip(chunk, utf8_bom_, error);
                    bom_scanned_ = !error;
                    return skip;
                }
                if (!pending_linefeed_ || chunk.empty()) return 0;
                pending_linefeed_ = false;
                return parse_flags_[chunk.front() + CHAR_OFFSET] == ParseFlags::NEWLINE ? 1 : 0;
            }

            static CSVParseWindowResult window_result(size_t consumed, size_t skipped) noexcept {
                CSVParseWindowResult result;
                result.complete_prefix_length = consumed + skipped;
                result.skipped_prefix_length = skipped;
                return result;
            }

            void note_linefeed(const ParserChunkResult& result, size_t chunk_size) noexcept {
                if (result.complete_prefix_length == chunk_size && result.ending_state.pending_linefeed) {
                    reset_with_initial_state({});
                    pending_linefeed_ = true;
                }
            }

#if CSV_ENABLE_THREADS
            const std::shared_ptr<parallel::IndexedTaskPool>& task_pool() {
                if (!task_pool_) {
                    task_pool_ = std::make_shared<parallel::IndexedTaskPool>(worker_count_);
                }
                return task_pool_;
            }

            size_t speculative_slice_size(const CSVSourceWindow& window, size_t budget) const noexcept {
                // For seekless input the highest offset read so far is the
                // lower bound on its size.
                if (!use_speculative_parallel_ || window.offset + window.bytes.size() < minimum_source_extent_) {
                    return window.bytes.size();
                }
                // A short request may reuse a larger preview or retained tail.
                const size_t window_size = std::max(budget, window.bytes.size());
                return window_size / worker_count_ + (window_size % worker_count_ != 0);
            }

            template<typename Parser, typename Output>
            size_t parse_speculative_window(Parser& parser, csv::string_view chunk,
                const std::shared_ptr<void>& owner, size_t base_offset, size_t slice_size,
                bool source_exhausted, Output& output) {
                const auto chunks = speculative::make_speculative_parse_chunks(
                    chunk, owner, slice_size, scanner_, base_offset);
                const auto result = parser.parse_chunks(chunks, output, source_exhausted);
                return finish_speculative_window(result, chunk.size());
            }

            size_t finish_speculative_window(const speculative::ParallelCSVParseResult& result, size_t chunk_size) {
                // The consumer may inspect diagnostics after the first batch is published.
                std::lock_guard<std::mutex> lock(diagnostics_mutex_);
                speculative_diagnostics_.merge(result.diagnostics);
                note_linefeed(ParserChunkResult({}, result.ending_state, result.complete_prefix_length), chunk_size);
                return result.complete_prefix_length;
            }
#endif

            CSVParserCore<RowCollection, EagerClassify> serial_parser_;
#if CSV_ENABLE_THREADS
            using LocalParser = CSVParserCore<SingleThreadDeque<CSVRow>, EagerClassify>;
            std::unique_ptr<LocalParser> local_parser_;
            mutable std::mutex diagnostics_mutex_;
#endif
            SpeculativeParseDiagnostics speculative_diagnostics_;

            /** Whether the first source window has been checked for a Unicode BOM. */
            bool bom_scanned_ = false;
            bool utf8_bom_ = false;
            bool pending_linefeed_ = false;
            ParseFlagMap parse_flags_;
            WhitespaceMap ws_flags_;
            std::unique_ptr<BoundScanner> bound_scanner_;
#if CSV_ENABLE_THREADS
            ColNamesPtr col_names_;
            speculative::SpeculativeScanner scanner_;
            bool use_speculative_parallel_ = false;
            size_t worker_count_ = 1;
            size_t minimum_source_extent_ = 0;
            std::shared_ptr<parallel::IndexedTaskPool> task_pool_;
            std::unique_ptr<speculative::ParallelCSVParser<EagerClassify>> speculative_parser_;
#endif
        };

        inline std::unique_ptr<ICSVParseOrchestrator> make_csv_parse_orchestrator(
            const ParseFlagMap& parse_flags,
            const WhitespaceMap& ws_flags,
            const CSVFormat& format,
            size_t source_size,
            const ColNamesPtr& col_names,
            bool enable_speculative_parallel,
            bool source_size_known
        ) {
            if (format.is_eager_field_classification_enabled()) {
                return std::unique_ptr<ICSVParseOrchestrator>(new CSVParseOrchestrator<true>(
                    parse_flags,
                    ws_flags,
                    format,
                    source_size,
                    col_names,
                    enable_speculative_parallel,
                    source_size_known
                ));
            }

            return std::unique_ptr<ICSVParseOrchestrator>(new CSVParseOrchestrator<false>(
                    parse_flags,
                    ws_flags,
                    format,
                    source_size,
                    col_names,
                    enable_speculative_parallel,
                    source_size_known
                ));
        }
        }
    }
}
