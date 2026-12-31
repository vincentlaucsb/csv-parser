/** @file
 *  @brief Contains CSV parser source-adapter declarations and format helpers.
 */

#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <exception>
#include <fstream>
#include <functional>
#include <limits>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#if !defined(__EMSCRIPTEN__)
#include "../../external/mio.hpp"
#endif
#include "../col_names.hpp"
#include "../common.hpp"
#include "../csv_exceptions.hpp"
#include "../csv_format.hpp"
#include "core.hpp"
#include "bound_row.hpp"
#include "../csv_row.hpp"
#include "../reader_queue.hpp"
#include "../speculative/diagnostics.hpp"
#include "../speculative/parallel_parser.hpp"

namespace csv {
    namespace internals {
        // Count embedded null bytes and omit only the literal's terminator.
        template<size_t N>
        inline bool starts_with_literal(csv::string_view data, const char (&prefix)[N]) noexcept {
            constexpr size_t length = N - 1;
            return length == 0 || (data.size() >= length && std::memcmp(data.data(), prefix, length) == 0);
        }

        /** Return leading BOM bytes to skip, reporting unsupported Unicode encodings.
         *
         *  BOM handling happens at the source-window level (CSVParseOrchestrator and
         *  format guessing); CSVParserCore only ever sees BOM-free bytes.
         */
        size_t get_bom_skip(csv::string_view data, bool& utf8_bom, CSVError& error);

        namespace parser {
        struct GuessScore {
            size_t header;
            size_t mode_row_length;
            double score;
            RecordSample sample;
        };

        GuessScore calculate_score(csv::string_view head, const CSVFormat& format);

        /** Guess the delimiter used by a delimiter-separated values file.
         *
         *  Rows are scored with the quoting and trimming of `dialect`.
         */
        CSVGuessResult guess_format(
            csv::string_view head, const std::vector<char>& delims, CSVError& error,
            const CSVFormat& dialect = CSVFormat(), RecordSample* sample = nullptr);

        template<typename TStream>
        size_t read_stream_bytes(TStream& source, char* destination, size_t size, CSVError& error) {
#if !CSV_EXCEPTIONS_ENABLED
            if (source.exceptions() != std::ios::goodbit) {
                fail_static(error, CSVErrorCode::InvalidArgument,
                    "Explicit CSV reads require a non-throwing stream exception mask.");
                return 0;
            }
#endif
            CSV_TRY {
                source.read(destination, static_cast<std::streamsize>(size));
            }
            CSV_CATCH((const std::ios_base::failure&), {
                if (!source.eof() || source.bad()) {
                    fail_static(error, CSVErrorCode::ReadFailed, ERROR_STREAM_READ_FAILURE);
                    return 0;
                }
            })
            if (source.bad() || (source.fail() && !source.eof())) {
                fail_static(error, CSVErrorCode::ReadFailed, ERROR_STREAM_READ_FAILURE);
                return 0;
            }
            return static_cast<size_t>(source.gcount());
        }

        /** Read the first 500KB from a seekless stream source. */
        template<typename TStream,
            csv::enable_if_t<std::is_base_of<std::istream, TStream>::value, int> = 0>
        std::string get_csv_head_stream(TStream& source, CSVError& error) {
            error.clear();
            std::string buf(CSV_HEAD_PREVIEW_SIZE, '\0');
            buf.resize(read_stream_bytes(source, &buf[0], buf.size(), error));
            return buf;
        }

#if defined(__EMSCRIPTEN__)
        /** Open a file-backed source and read the first 500KB through the stream path. */
        std::string get_csv_head_stream(csv::string_view filename, CSVError& error);
#endif

#if !defined(__EMSCRIPTEN__)
        /** Read the format preview and obtain the total size for the mmap adapter. */
        std::pair<std::string, size_t> get_csv_head_mmap(csv::string_view filename, CSVError& error,
            size_t budget = CSV_HEAD_PREVIEW_SIZE);
#endif

        /** Read the format preview from a file. */
        std::string get_csv_head(csv::string_view filename, CSVError& error);

        struct ResolvedFormat {
            CSVFormat format;
            size_t n_cols = 0;
            bool background = false;
        };

        class CSVParserDriverBase;
        }
    }

    /** @brief Guess the delimiter, header row, and mode column count of a CSV file
         *
         *  **Heuristic:** For each candidate delimiter, calculate a score based on
         *  the most common row length (mode). The delimiter with the highest score wins.
         *
         *  **Header Detection:**
         *  - If the first row has >= columns than the mode, it's treated as the header
         *  - Otherwise, the first row with the mode length is treated as the header
         *
         *  This approach handles:
         *  - Headers with trailing delimiters or optional columns (wider than data rows)
         *  - Comment lines before the actual header (first row shorter than mode)
         *  - Standard CSVs where first row is the header
         *
        *  @note Score = (row_length * count_of_rows_with_that_length)
        *  @note Also returns inferred mode-width column count (CSVGuessResult::n_cols)
         */
    /** Infer a file's format, reporting source and encoding failures. */
    inline CSVGuessResult try_guess_format(csv::string_view filename, CSVError& error,
        const std::vector<char>& delims = { ',', '|', '\t', ';', '^', '~' }) {
        error.clear();
        auto head = internals::parser::get_csv_head(filename, error);
        if (error) return {',', 0, 0};
        return internals::parser::guess_format(head, delims, error);
    }

#if CSV_EXCEPTIONS_ENABLED
    inline CSVGuessResult guess_format(csv::string_view filename,
        const std::vector<char>& delims = { ',', '|', '\t', ';', '^', '~' }) {
        return internals::checked_call([&](CSVError& error) { return try_guess_format(filename, error, delims); });
    }
#endif

    namespace internals {
        namespace parser {

        struct CSVSourceWindow {
            csv::string_view bytes;
            std::shared_ptr<void> owner;
            size_t offset = 0;
            size_t capacity = 0; // Stream buffer capacity, including any consumed prefix.
            size_t staged_budget = 0; // A provisional physical window below the stream's threshold.
            bool exhausted = false;
            enum class Preview { None, File, Stream };
            Preview preview = Preview::None;
        };

#if CSV_ENABLE_THREADS
        using ParseBoundWindow = std::function<speculative::ParallelCSVParseResult(
            const CSVSourceWindow&, const ParseFlagMap&, const WhitespaceMap&,
            const std::shared_ptr<parallel::IndexedTaskPool>&,
            const std::vector<speculative::SpeculativeParseChunk>&)>;
#endif

        // One dispatch per input window. The row callback itself remains
        // statically typed inside the scanner output policy.
        using ParseDirectWindow = std::function<ParserChunkResult(
            csv::string_view, size_t, bool, const ParseFlagMap&, const WhitespaceMap&)>;

        class ICSVParseOrchestrator {
        public:
            virtual ~ICSVParseOrchestrator() {}

            virtual size_t worker_count() const noexcept = 0;
            virtual SpeculativeParseDiagnostics diagnostics() const noexcept = 0;
            virtual bool utf8_bom() const noexcept = 0;
            virtual void reset_with_initial_state(ParserDFAState state) noexcept = 0;

            virtual void set_output(RowCollection&) = 0;
#if CSV_ENABLE_THREADS
            virtual void set_output(SingleThreadDeque<CSVRow>&) = 0;
#endif
            virtual CSVRow pop_header() = 0;
            virtual CSVParseWindowResult parse_window(
                const CSVSourceWindow&, size_t budget, CSVError& error
            ) = 0;

            virtual CSVParseWindowResult parse_direct(
                const CSVSourceWindow&, const ParseDirectWindow&, CSVError&) = 0;
            virtual CSVParseWindowResult parse_header(
                const CSVSourceWindow&, size_t limit, CSVError&) = 0;
            virtual CSVParseWindowResult parse_bound(
                const CSVSourceWindow&, BoundRowSink&, bool resume, CSVError&) = 0;
#if CSV_ENABLE_THREADS
            virtual CSVParseWindowResult parse_bound_window(
                const CSVSourceWindow&, size_t, const ParseBoundWindow&, CSVError&) = 0;
#endif
        };

        // The factory borrows the driver's settings only during construction.
        struct CSVParseOrchestratorArgs {
            const ParseFlagMap& parse_flags;
            const WhitespaceMap& ws_flags;
            const CSVFormat& format;
            const ColNamesPtr& col_names;
            size_t source_size;
            bool source_size_known;
        };

        inline std::unique_ptr<ICSVParseOrchestrator> make_csv_parse_orchestrator(
            const CSVParseOrchestratorArgs& args);

        /** Abstract base class for source adapters.
         *
         *  It preserves the existing parser API while delegating byte-level
         *  parsing to CSVParserCore.
         */
        class CSVParserDriverBase : public CSVParserCore<> {
        public:
            CSVParserDriverBase() = default;
            CSVParserDriverBase(const CSVFormat&, const ColNamesPtr&);

            virtual ~CSVParserDriverBase() {}

            /** Source errors are read by the consumer only after joining its scheduler. */
            const CSVError& error() const noexcept { return error_; }

            /** Whether or not we have reached the end of source */
            bool eof() const noexcept { return this->eof_; }

            const ResolvedFormat& get_resolved_format() const noexcept { return format; }

            /** Parse the next block of data */
            virtual void next(size_t bytes = CSV_CHUNK_SIZE_DEFAULT);

            /** Share the automatic budget between input and decoded CSVRow
             *  bytes. read_window retries long records at the full budget.
             *  Explicit budgets and bound reads keep their original windows. */
            size_t row_window_budget() const {
                const auto budget = format.format.get_chunk_size();
                // Avoid a second parse window when the entire file fits in one.
                const bool fits = source_size_ != 0 && source_size_ <= budget;
                return uses_automatic_source_budget() && !fits ? budget / 2 : budget;
            }

            void next_rows() { next(row_window_budget()); }

#if CSV_ENABLE_THREADS
            void next_callback_window(const ParseBoundWindow& parse) {
                next_bound_window(row_window_budget(), parse);
            }
#endif

            void set_output(RowCollection& output) {
                CSVParserCore<>::set_output(output);
                parse_orchestrator_->set_output(output);
            }

            void set_output(ReaderQueue<CSVRow>& queue) {
#if CSV_ENABLE_THREADS
                if (queue.shared()) {
                    set_output(*queue.shared());
                    return;
                }
#endif
                parse_orchestrator_->set_output(queue.local());
            }

            void next_direct(const ParseDirectWindow& parse, bool retain_suffix);
            void next_header(size_t bytes, size_t limit);
            CSVRow pop_header_row();
            size_t record_capacity_hint(size_t record_size, bool native) const;
            bool next_bound(size_t bytes, BoundRowSink& sink);

            template<class Plan, class Record>
            CSV_FORCE_INLINE bool next_typed(const Plan& plan, Record& row) {
                // Leave BOM processing and window refills to next_bound.
                if (refill_window_ || window_.offset == 0 || eof_ || error_) return false;
                const auto* sentinels = this->scalar_sentinels();
                if (!sentinels) return false;
                const size_t consumed = plan.read_record(window_.bytes, *sentinels, this->parse_flags_, window_.owner, row);
                if (!consumed) return false;
#ifdef CSV_TRACE_CAPTURE
                CSV_TRACE_CAPTURE(dense, window_.offset, consumed);
#endif
                consume_window(consumed, false);
                return true;
            }

            csv::string_view resident_text(size_t offset) const noexcept;
#if CSV_ENABLE_THREADS
            void resume_at_record(size_t offset);

            bool callback_prefetch_eligible() const noexcept {
                return source_size_ > format.format.get_chunk_size();
            }

            template<class Plan, class Record>
            void next_bound_window(size_t bytes, const Plan& plan, ThreadSafeDeque<Record>& output) {
                using Parser = BoundChunkParser<Plan, Record>;
                using Rows = std::vector<Record>;
                next_bound_window(bytes,
                    [&plan, &output](const CSVSourceWindow& window, const ParseFlagMap& flags,
                        const WhitespaceMap& whitespace, const std::shared_ptr<parallel::IndexedTaskPool>& pool,
                        const std::vector<speculative::SpeculativeParseChunk>& chunks)
                        -> speculative::ParallelCSVParseResult {
                        if (!chunks.empty()) {
                            speculative::ParallelChunkParser<Parser, Rows, const Plan*> parser(
                                flags, whitespace, pool, &plan);
                            return parser.parse_chunks(chunks, output, window.exhausted);
                        }
                        Parser parser(flags, whitespace, &plan);
                        Rows rows;
                        const auto parsed = parser.parse_chunk(
                            window.bytes, window.owner, rows, ParserChunkOptions({}, window.offset));
                        if (window.exhausted) parser.end_feed();
                        csv_append_rows(output, std::move(rows));
                        speculative::ParallelCSVParseResult result;
                        result.complete_prefix_length = window.exhausted
                            ? window.bytes.size() : parsed.complete_prefix_length;
                        result.ending_state = parsed.ending_state;
                        return result;
                    });
            }
#endif

            virtual SpeculativeParseDiagnostics speculative_diagnostics() const noexcept {
                return this->parse_orchestrator_
                    ? this->parse_orchestrator_->diagnostics()
                    : SpeculativeParseDiagnostics();
            }

            virtual size_t parse_worker_count() const noexcept {
                return this->parse_orchestrator_
                    ? this->parse_orchestrator_->worker_count()
                    : 1;
            }

            virtual bool utf8_bom() const noexcept {
                return this->parse_orchestrator_
                    ? this->parse_orchestrator_->utf8_bom()
                    : false;
            }

        protected:
            /** @name Current Stream/File State */
            ///@{
            bool eof_ = false;
            CSVError error_;

            ResolvedFormat format;

            /** The size of the incoming CSV */
            size_t source_size_ = 0;
            ///@}

            std::unique_ptr<ICSVParseOrchestrator> parse_orchestrator_;

            void resolve_format_from_head(const CSVFormat& source_format, CSVSourceWindow&& preview);
            bool uses_automatic_source_budget() const noexcept { return !format.format.chunk_size_explicitly_set_; }

            virtual CSVSourceWindow load_window(CSVSourceWindow& remainder, size_t budget) = 0;
            // A stream can reach its byte limit before its EOF flag is set.
            virtual bool probe_source_eof() { return false; }

        private:
            template<class Parse>
            bool read_window(size_t bytes, const Parse& parse, bool retain_completed);
#if CSV_ENABLE_THREADS
            void next_bound_window(size_t bytes, const ParseBoundWindow& parse);
#endif
            bool prepare_window(size_t bytes);
            void consume_window(size_t consumed, bool refill);
            bool retry_incomplete_window(size_t budget, bool short_window, size_t consumed);

            // View of the entire backing allocation or mapping, owned by window_.
            // Queued width errors and bound replay use it until the next physical read.
            csv::string_view resident_bytes_;
            size_t resident_offset_ = 0;
            CSVSourceWindow window_;
            RecordSample guessed_sample_;
            bool refill_window_ = true;
            bool resume_bound_ = false;
        };
        }
    }
}
