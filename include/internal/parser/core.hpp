/** @file
 *  @brief Focused CSV byte parser core.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "../basic_csv_parser_simd.hpp"
#include "../col_names.hpp"
#include "../common.hpp"
#include "../csv_exceptions.hpp"
#include "../csv_format.hpp"
#include "../csv_row.hpp"
#include "../row_deque.hpp"

namespace csv {
    namespace internals {
        constexpr size_t UNINITIALIZED_FIELD = static_cast<size_t>(-1);

        /** Helper constexpr function to initialize an array with all the elements set to value. */
        template<typename OutArray, typename T = typename OutArray::type>
        CSV_CONST CONSTEXPR_17 OutArray arrayToDefault(T&& value)
        {
            OutArray a {};
            for (auto& e : a)
                 e = value;
            return a;
        }

        /** Create a vector v where each index i corresponds to the
         *  ASCII number for a character and, v[i + 128] labels it according to
         *  the CSVReader::ParseFlags enum
         */
        CSV_CONST CONSTEXPR_17 ParseFlagMap make_parse_flags(char delimiter) {
            auto ret = arrayToDefault<ParseFlagMap>(ParseFlags::NOT_SPECIAL);
            ret[delimiter + CHAR_OFFSET] = ParseFlags::DELIMITER;
            ret['\r' + CHAR_OFFSET] = ParseFlags::CARRIAGE_RETURN;
            ret['\n' + CHAR_OFFSET] = ParseFlags::NEWLINE;
            return ret;
        }

        /** Create a vector v where each index i corresponds to the
         *  ASCII number for a character and, v[i + 128] labels it according to
         *  the CSVReader::ParseFlags enum
         */
        CSV_CONST CONSTEXPR_17 ParseFlagMap make_parse_flags(char delimiter, char quote_char) {
            std::array<ParseFlags, 256> ret = make_parse_flags(delimiter);
            ret[quote_char + CHAR_OFFSET] = ParseFlags::QUOTE;
            return ret;
        }

        inline char infer_char_for_flag(
            const ParseFlagMap& parse_flags,
            ParseFlags target,
            char fallback
        ) noexcept {
            for (size_t i = 0; i < parse_flags.size(); ++i) {
                if (parse_flags[i] == target) {
                    return static_cast<char>(static_cast<int>(i) - CHAR_OFFSET);
                }
            }

            return fallback;
        }

        inline char infer_delimiter(const ParseFlagMap& parse_flags) noexcept {
            return infer_char_for_flag(parse_flags, ParseFlags::DELIMITER, ',');
        }

        // fallback is returned when no QUOTE flag exists in parse_flags (e.g. no_quote mode).
        // Pass the delimiter so SIMD stops there instead of on a byte that is NOT_SPECIAL.
        inline char infer_quote_char(const ParseFlagMap& parse_flags, char fallback = '"') noexcept {
            return infer_char_for_flag(parse_flags, ParseFlags::QUOTE, fallback);
        }

        /** Create a vector v where each index i corresponds to the
         *  ASCII number for a character c and, v[i + 128] is true if
         *  c is a whitespace character
         */
        CSV_CONST CONSTEXPR_17 WhitespaceMap make_ws_flags(const char* ws_chars, size_t n_chars) {
            auto ret = arrayToDefault<WhitespaceMap>(false);
            for (size_t j = 0; j < n_chars; j++) {
                ret[ws_chars[j] + CHAR_OFFSET] = true;
            }
            return ret;
        }

        inline WhitespaceMap make_ws_flags(const std::vector<char>& flags) {
            return make_ws_flags(flags.data(), flags.size());
        }

        /** Explicit DFA state at a parse boundary.
         *
         *  This is intentionally about parser control flow, not field metadata.
         *  `pending_quote` represents the ambiguous case where a chunk ended at
         *  a quote while already inside a quoted field; the next byte determines
         *  whether that quote closes the field, escapes a quote, or is kept as
         *  non-strict literal content.
         */
        struct ParserDFAState {
            ParserDFAState() noexcept = default;
            ParserDFAState(
                bool quote_escape,
                bool pending_quote = false,
                bool pending_linefeed = false
            ) noexcept
                : quote_escape(quote_escape),
                  pending_quote(pending_quote),
                  pending_linefeed(pending_linefeed) {}

            bool quote_escape = false;
            bool pending_quote = false;
            bool pending_linefeed = false;
        };

        inline bool parser_dfa_state_equal(ParserDFAState lhs, ParserDFAState rhs) noexcept {
            return lhs.quote_escape == rhs.quote_escape
                && lhs.pending_quote == rhs.pending_quote
                && lhs.pending_linefeed == rhs.pending_linefeed;
        }

        struct ParserChunkOptions {
            ParserChunkOptions() noexcept = default;
            explicit ParserChunkOptions(
                ParserDFAState initial_state,
                size_t source_start = 0
            ) noexcept
                : initial_state(initial_state),
                  source_start(source_start) {}

            ParserDFAState initial_state;
            size_t source_start = 0;
        };

        struct ParserChunkResult {
            enum : size_t { no_row = static_cast<size_t>(-1) };

            ParserChunkResult() noexcept = default;
            ParserChunkResult(
                ParserDFAState initial_state,
                ParserDFAState ending_state,
                size_t complete_prefix_length,
                size_t first_row_raw_end = no_row
            ) noexcept
                : initial_state(initial_state),
                  ending_state(ending_state),
                  complete_prefix_length(complete_prefix_length),
                  first_row_raw_end(first_row_raw_end) {}

            ParserDFAState initial_state;
            ParserDFAState ending_state;
            size_t complete_prefix_length = 0;
            /** Window-relative end of the first emitted row, excluding its terminator. */
            size_t first_row_raw_end = no_row;
        };

        struct CSVParseWindowResult {
            /** Source bytes fully consumed by this window, including skipped_prefix_length. */
            size_t complete_prefix_length = 0;

            /** Leading source bytes consumed without being parsed (a UTF-8 BOM). */
            size_t skipped_prefix_length = 0;

            /** Whether this window produced at least one complete row. */
            bool completed_row() const noexcept {
                return this->complete_prefix_length > this->skipped_prefix_length;
            }
        };
    }

    /** Standard type for storing collection of rows. */
    using RowCollection = internals::ThreadSafeDeque<CSVRow>;

    namespace internals {
        /** Default parse policy hook.
         *
         *  The permissive policy intentionally does nothing. Calls are direct
         *  template calls that optimize away in the default parser, leaving a
         *  zero-cost extension point for future validation policies.
         */
        struct PermissiveParsePolicy {
            void begin_chunk(const RawCSVDataPtr&) noexcept {}
            void push_field(const RawCSVField&) noexcept {}
            void end_row(const CSVRow&) noexcept {}
        };

        inline size_t compact_doubled_quotes(
            csv::string_view field,
            char* out,
            const ParseFlagMap& parse_flags
        ) noexcept {
            size_t length = 0;
            size_t i = 0;
            while (i < field.size()) {
                const bool doubled_quote = parse_flags[field[i] + CHAR_OFFSET] == ParseFlags::QUOTE
                    && i + 1 < field.size()
                    && parse_flags[field[i + 1] + CHAR_OFFSET] == ParseFlags::QUOTE;
                out[length++] = field[i];
                i += doubled_quote ? 2 : 1;
            }
            return length;
        }

        inline void csv_push_row(RowCollection& sink, CSVRow&& row) {
            sink.push_back(std::move(row));
        }

        inline void csv_push_row(std::vector<CSVRow>& sink, CSVRow&& row) {
            sink.push_back(std::move(row));
        }

        template<class Row>
        inline void csv_append_rows(internals::ThreadSafeDeque<Row>& sink, std::vector<Row>&& rows) {
            sink.append_rows(std::move(rows));
        }

        template<class Row>
        inline void csv_append_rows(std::vector<Row>& sink, std::vector<Row>&& rows) {
            if (rows.empty()) {
                return;
            }

            sink.reserve(sink.size() + rows.size());
            for (auto& row : rows) {
                sink.push_back(std::move(row));
            }
        }

        /** Store the completed fields in chunk-owned storage, then publish a CSVRow view. */
        template<typename RowSink, bool EagerClassify, typename ParsePolicy, bool CompactStorage = false>
        class CSVRowOutput {
        public:
            using Sink = RowSink;

            void set_output(Sink& output) noexcept { output_ = &output; }
            Sink& output() noexcept { return *output_; }
            void release_chunk() noexcept { data_.reset(); }

            void begin_chunk(
                csv::string_view bytes,
                std::shared_ptr<void> owner,
                size_t source_start,
                const ParseFlagMap& parse_flags,
                const WhitespaceMap& ws_flags,
                bool has_ws_trimming,
                const ColNamesPtr& col_names
            ) {
                IF_CONSTEXPR (CompactStorage) {
                    data_ = std::make_shared<RawCSVData>(PAGE_SIZE / sizeof(RawCSVField), PAGE_SIZE);
                } else {
                    data_ = std::make_shared<RawCSVData>();
                }
                data_->parse_flags = parse_flags;
                data_->ws_flags = ws_flags;
                data_->has_ws_trimming = has_ws_trimming;
                data_->col_names = col_names;
                data_->_data = std::move(owner);
                data_->data = bytes;
                data_->source_start = source_start;
                data_->fields.reserve_for_source_size(bytes.size());
                IF_CONSTEXPR (EagerClassify) {
                    data_->field_scalars.reserve_for_source_size(bytes.size());
                }
                data_->quote_arena.reserve_for_source_size(bytes.size());
                policy_.begin_chunk(data_);
            }

            void push_field(size_t row_start, size_t, size_t field_start, size_t length, bool doubled_quote) {
                if (doubled_quote) {
                    // Allocate the original length as an upper bound, then compact doubled
                    // quotes in one pass. Wasting a byte per escaped quote pair is cheaper
                    // than scanning quote-heavy fields twice in the parser hot path.
                    const auto field = csv::string_view(data_->data).substr(row_start + field_start, length);
                    const auto allocation = data_->quote_arena.allocate_contiguous(length);
                    length = compact_doubled_quotes(field, allocation.data, data_->parse_flags);
                    field_start = allocation.offset;
                }
                auto& fields = data_->fields;
                fields.emplace_back(field_start, length, doubled_quote);
                const auto& stored = fields[fields.size() - 1];
                IF_CONSTEXPR (EagerClassify) {
                    const auto text = doubled_quote
                        ? data_->quote_arena.view(stored.start, stored.length)
                        : csv::string_view(data_->data).substr(row_start + stored.start, stored.length);
                    data_->field_scalars.emplace_back(classify_field_scalar(
                        data_->has_ws_trimming ? get_trimmed(text, data_->ws_flags) : text));
                }
                policy_.push_field(stored);
            }

            void end_row(size_t row_start, size_t raw_end, size_t field_count) {
                CSVRow row(data_, row_start, data_->fields.size() - field_count, field_count);
                row.data_end = raw_end;
                policy_.end_row(row);
                if (output_) csv_push_row(*output_, std::move(row));
            }

        private:
            Sink* output_ = nullptr;
            RawCSVDataPtr data_;
            ParsePolicy policy_;
        };

        /** Shared byte scanner, with synchronous field and record hooks on its output policy.
         *
         *  Field offsets are relative to their record, while record offsets are relative
         *  to the window. The caller keeps the bytes alive through the scan. An
         *  output policy that publishes views must retain the owner with those results.
         */
        template<typename OutputPolicy>
        class CSVScanner {
        public:
            using RowSink = typename OutputPolicy::Sink;

            CSVScanner() = default;

            CSVScanner(
                const CSVFormat& source_format,
                const ColNamesPtr& col_names
            ) : col_names_(col_names) {
                // Only initialize the fields that are stable before format resolution.
                // parse_flags_ and simd_sentinels_ are always set by resolve_format_from_head,
                // so there is no point computing them here with a placeholder delimiter.
                ws_flags_ = internals::make_ws_flags(
                    source_format.trim_chars.data(), source_format.trim_chars.size()
                );
                has_ws_trimming_ = !source_format.trim_chars.empty();
            }

            CSVScanner(
                const ParseFlagMap& parse_flags,
                const WhitespaceMap& ws_flags,
                OutputPolicy output_policy = OutputPolicy()
            ) : parse_flags_(parse_flags),
                ws_flags_(ws_flags),
                output_policy_(std::move(output_policy)) {
                const char d = internals::infer_delimiter(parse_flags);
                simd_sentinels_ = SentinelVecs(d, internals::infer_quote_char(parse_flags, d));
                has_ws_trimming_ = std::any_of(ws_flags.begin(), ws_flags.end(), [](bool b) { return b; });
            }

            CSVScanner(
                const ParseFlagMap& parse_flags,
                const WhitespaceMap& ws_flags,
                const ColNamesPtr& col_names
            ) : CSVScanner(parse_flags, ws_flags) {
                this->col_names_ = col_names;
            }

            /** Indicate the last block of data has been parsed. */
            void end_feed() {
                this->finish_eof();
            }

            CONSTEXPR_17 ParseFlags parse_flag(const char ch) const noexcept {
                return parse_flags_.data()[ch + CHAR_OFFSET];
            }

            CONSTEXPR_17 ParseFlags compound_parse_flag(const char ch) const noexcept {
                return quote_escape_flag(parse_flag(ch), this->quote_escape_);
            }

            void set_output(RowSink& output) noexcept {
                this->output_policy_.set_output(output);
            }

            RowSink& output() noexcept {
                return this->output_policy_.output();
            }

            OutputPolicy& output_policy() noexcept { return this->output_policy_; }

            void release_chunk() noexcept { this->output_policy_.release_chunk(); }

            /** Seed the DFA state for the next parse call. */
            void reset_with_initial_state(ParserDFAState state) noexcept {
                this->initial_state_ = state;
            }

            /** Convenience overload for callers that only care about quote state. */
            void reset_with_initial_state(bool starts_in_quoted, bool in_escape = false) noexcept {
                this->reset_with_initial_state(ParserDFAState{ starts_in_quoted, in_escape });
            }

            /** Return the DFA state observed when the most recent parse call stopped. */
            ParserDFAState ending_state() const noexcept {
                return this->ending_state_;
            }

            ParserChunkResult parse_chunk(
                csv::string_view chunk,
                std::shared_ptr<void> owner
            ) {
                return this->parse_prepared_chunk(
                    chunk,
                    std::move(owner),
                    ParserChunkOptions(this->initial_state_)
                );
            }

            ParserChunkResult parse_chunk(
                csv::string_view chunk,
                std::shared_ptr<void> owner,
                const ParserChunkOptions& options
            ) {
                return this->parse_prepared_chunk(chunk, std::move(owner), options);
            }

            ParserChunkResult parse_chunk(
                csv::string_view chunk,
                std::shared_ptr<void> owner,
                RowSink& output
            ) {
                return this->parse_chunk(
                    chunk,
                    std::move(owner),
                    output,
                    ParserChunkOptions(this->initial_state_)
                );
            }

            ParserChunkResult parse_chunk(
                csv::string_view chunk,
                std::shared_ptr<void> owner,
                RowSink& output,
                size_t source_start
            ) {
                return this->parse_chunk(
                    chunk,
                    std::move(owner),
                    output,
                    ParserChunkOptions(this->initial_state_, source_start)
                );
            }

            ParserChunkResult parse_chunk(
                csv::string_view chunk,
                std::shared_ptr<void> owner,
                RowSink& output,
                const ParserChunkOptions& options
            ) {
                this->set_output(output);
                return this->parse_prepared_chunk(
                    chunk,
                    std::move(owner),
                    options
                );
            }

            /** Parse at most max_rows records, including an unterminated record at EOF. */
            ParserChunkResult parse_prefix(
                csv::string_view chunk,
                std::shared_ptr<void> owner,
                RowSink& output,
                const ParserChunkOptions& options,
                size_t max_rows,
                bool source_exhausted
            ) {
                this->set_output(output);
                this->prepare_chunk(chunk, std::move(owner), options);
                return this->parse_prepared_prefix(options.initial_state, max_rows, source_exhausted);
            }

            /** Resume at a completed record boundary in the same chunk, reporting offsets relative to that boundary. */
            ParserChunkResult resume_prefix(RowSink& output, bool source_exhausted) {
                this->set_output(output);
                const size_t previous_row_start = this->row_start_;
                this->first_row_raw_end_ = ParserChunkResult::no_row;
                auto result = this->parse_prepared_prefix(this->current_dfa_state(), 1, source_exhausted);
                result.complete_prefix_length -= previous_row_start;
                if (result.first_row_raw_end != ParserChunkResult::no_row) {
                    result.first_row_raw_end -= previous_row_start;
                }
                return result;
            }

        protected:
            void set_col_names(const ColNamesPtr& col_names) {
                this->col_names_ = col_names;
            }

            void set_whitespace_flags(const WhitespaceMap& ws_flags) {
                this->ws_flags_ = ws_flags;
                this->has_ws_trimming_ = std::any_of(ws_flags.begin(), ws_flags.end(), [](bool b) { return b; });
            }

            void set_parse_flags(const ParseFlagMap& parse_flags) {
                this->parse_flags_ = parse_flags;
                const char d = internals::infer_delimiter(parse_flags);
                this->simd_sentinels_ = SentinelVecs(d, internals::infer_quote_char(parse_flags, d));
            }

            void set_parse_flags(const ParseFlagMap& parse_flags, char delimiter, char quote_char) {
                this->parse_flags_ = parse_flags;
                this->simd_sentinels_ = SentinelVecs(delimiter, quote_char);
            }

            /** @name Current Parser State */
            ///@{
            ColNamesPtr col_names_ = nullptr;

            /** Precomputed SIMD broadcast vectors for find_next_non_special. */
            SentinelVecs simd_sentinels_;
            StructuralMasks structural_masks_;

            /** An array where the (i + 128)th slot gives the ParseFlags for ASCII character i. */
            ParseFlagMap parse_flags_;
            ///@}

            const WhitespaceMap& whitespace_flags() const noexcept {
                return this->ws_flags_;
            }

        private:
            /** An array where the (i + 128)th slot determines whether ASCII character i should
             *  be trimmed.
             */
            WhitespaceMap ws_flags_;

            /** True when at least one whitespace trim character is configured.
             *  Used to skip trim loops entirely in the common no-trim case.
             */
            bool has_ws_trimming_ = false;
            bool quote_escape_ = false;
            bool pending_quote_ = false;
            bool pending_linefeed_ = false;
            bool field_has_double_quote_ = false;
            ParserDFAState initial_state_;
            ParserDFAState ending_state_;

            /** Where we are in the current data block. */
            size_t data_pos_ = 0;

            csv::string_view bytes_;
            OutputPolicy output_policy_;
            size_t row_start_ = 0;
            size_t field_count_ = 0;
            size_t first_row_raw_end_ = ParserChunkResult::no_row;
            size_t field_start_ = UNINITIALIZED_FIELD;
            size_t field_length_ = 0;
            bool start_boundary_pending_ = false;

            CONSTEXPR_17 bool ws_flag(const char ch) const noexcept {
                return ws_flags_.data()[ch + CHAR_OFFSET];
            }

            template<bool Bounded>
            void parse(size_t& remaining_rows) {
                const auto& in = this->bytes_;

                // Resolve any pending state from the previous chunk in speculative parsing
                if (this->start_boundary_pending_) {
                    this->resolve_pending_linefeed_at_start(in);
                    this->resolve_pending_quote_at_start(in);
                    this->start_boundary_pending_ = false;
                }

                // BEGIN PROTECTED DFA LOOP (checked by csv_parser_dfa_loop)
                while (this->data_pos_ < in.size()) {
                    const size_t raw_end = this->data_pos_;
                    switch (compound_parse_flag(in[this->data_pos_])) {
                    case ParseFlags::DELIMITER:
                        this->push_field();
                        this->data_pos_++;
                        break;

                    case ParseFlags::CARRIAGE_RETURN:
                        if (this->data_pos_ + 1 == in.size()) {
                            this->pending_linefeed_ = true;
                            this->data_pos_++;
                            this->finish_row(raw_end);
                            IF_CONSTEXPR (Bounded) {
                                if (--remaining_rows == 0) return;
                            }
                            break;
                        }
                        else if (parse_flag(in[this->data_pos_ + 1]) == ParseFlags::NEWLINE) {
                            this->data_pos_++;
                        }

                        CSV_FALLTHROUGH;

                    case ParseFlags::NEWLINE:
                        this->data_pos_++;
                        this->finish_row(raw_end);
                        IF_CONSTEXPR (Bounded) {
                            if (--remaining_rows == 0) return;
                        }
                        break;

                    case ParseFlags::NOT_SPECIAL:
                        this->parse_field();
                        break;

                    case ParseFlags::QUOTE_ESCAPE_QUOTE:
                        if (data_pos_ + 1 == in.size()) {
                            this->pending_quote_ = true;
                            return;
                        }
                        else if (data_pos_ + 1 < in.size()) {
                            auto next_ch = parse_flag(in[data_pos_ + 1]);
                            if (next_ch >= ParseFlags::DELIMITER) {
                                quote_escape_ = false;
                                data_pos_++;
                                break;
                            }
                            else if (next_ch == ParseFlags::QUOTE) {
                                data_pos_ += 2;
                                this->field_length_ += 2;
                                this->field_has_double_quote_ = true;
                                break;
                            }
                        }

                        this->field_length_++;
                        data_pos_++;
                        break;

                    default:
                        if (this->field_length_ == 0) {
                            quote_escape_ = true;
                            data_pos_++;
                            if (field_start_ == UNINITIALIZED_FIELD && data_pos_ < in.size() && !ws_flag(in[data_pos_]))
                                field_start_ = data_pos_ - this->row_start_;
                            break;
                        }

                        this->field_length_++;
                        data_pos_++;
                        break;
                    }
                }
                // END PROTECTED DFA LOOP
            }

            void resolve_pending_quote_at_start(csv::string_view in) {
                using internals::ParseFlags;

                if (!this->pending_quote_ || this->data_pos_ >= in.size()) {
                    return;
                }

                const ParseFlags next_ch = this->parse_flag(in[this->data_pos_]);
                this->pending_quote_ = false;

                if (next_ch >= ParseFlags::DELIMITER) {
                    this->quote_escape_ = false;
                    return;
                }

                if (next_ch == ParseFlags::QUOTE) {
                    this->quote_escape_ = true;
                    this->field_has_double_quote_ = true;
                    this->field_length_++;
                    this->data_pos_++;
                    return;
                }

                this->quote_escape_ = true;
                this->field_length_++;
            }

            void resolve_pending_linefeed_at_start(csv::string_view in) {
                using internals::ParseFlags;

                if (!this->pending_linefeed_ || this->data_pos_ >= in.size()) {
                    return;
                }

                this->pending_linefeed_ = false;
                if (this->parse_flag(in[this->data_pos_]) == ParseFlags::NEWLINE) {
                    this->data_pos_++;
                    this->row_start_ = this->data_pos_;
                }
            }

            void parse_field() noexcept {
                using internals::ParseFlags;
                const auto& in = this->bytes_;

                if (field_start_ == UNINITIALIZED_FIELD)
                    field_start_ = data_pos_ - row_start_;

                // The DFA already classified this byte as NOT_SPECIAL.
                ++data_pos_;

#if defined(CSV_SIMD_AVX2) || defined(CSV_SIMD_SSE2) || defined(CSV_SIMD_NEON)
                data_pos_ = find_next_non_special(in, data_pos_, simd_sentinels_,
                    quote_escape_, structural_masks_);
#endif

                while (data_pos_ < in.size() && compound_parse_flag(in[data_pos_]) == ParseFlags::NOT_SPECIAL)
                    data_pos_++;

                field_length_ = data_pos_ - (field_start_ + row_start_);
            }

            /** Finish parsing the current field. */
            void push_field() {
                const size_t field_start = this->field_start_ == UNINITIALIZED_FIELD
                    ? 0
                    : this->field_start_;
                this->output_policy_.push_field(
                    this->row_start_, this->field_count_, field_start,
                    this->field_length_, this->field_has_double_quote_
                );
                ++this->field_count_;
                this->field_has_double_quote_ = false;
                this->field_start_ = UNINITIALIZED_FIELD;
                this->field_length_ = 0;
            }

            void finish_row(size_t raw_end) {
                if (this->field_length_ > 0
                    || this->field_start_ != UNINITIALIZED_FIELD
                    || this->field_count_ != 0) {
                    this->push_field();
                }
                this->emit_row(raw_end, this->data_pos_);
            }

            void emit_row(size_t raw_end, size_t next_start) {
                this->output_policy_.end_row(this->row_start_, raw_end, this->field_count_);
                if (this->first_row_raw_end_ == ParserChunkResult::no_row) {
                    this->first_row_raw_end_ = raw_end;
                }
                this->field_count_ = 0;
                this->row_start_ = next_start;
            }

            void finish_eof() {
                const bool empty_last_field = this->row_start_ < this->bytes_.size()
                    && (parse_flag(this->bytes_.back()) == ParseFlags::DELIMITER
                        || parse_flag(this->bytes_.back()) == ParseFlags::QUOTE);

                if (this->field_length_ > 0 || empty_last_field) {
                    this->push_field();
                }

                if (this->field_count_ != 0) {
                    this->data_pos_ = this->bytes_.size();
                    this->emit_row(this->data_pos_, this->data_pos_);
                }
            }

            void prepare_chunk(
                csv::string_view chunk,
                std::shared_ptr<void> owner,
                const ParserChunkOptions& options
            ) {
                this->bytes_ = chunk;
                this->data_pos_ = 0;
                // A new window may reuse the same allocation. resume_prefix()
                // stays in the current window and can keep its remaining bits.
                this->structural_masks_.block_end = 0;
                this->row_start_ = 0;
                this->field_count_ = 0;
                this->field_start_ = UNINITIALIZED_FIELD;
                this->field_length_ = 0;
                this->field_has_double_quote_ = false;
                this->first_row_raw_end_ = ParserChunkResult::no_row;
                this->quote_escape_ = options.initial_state.quote_escape;
                this->pending_quote_ = options.initial_state.pending_quote;
                this->pending_linefeed_ = options.initial_state.pending_linefeed;
                this->start_boundary_pending_ = true;
                this->output_policy_.begin_chunk(
                    chunk, std::move(owner), options.source_start, this->parse_flags_,
                    this->ws_flags_, this->has_ws_trimming_, this->col_names_
                );
            }

            ParserChunkResult parse_prepared_chunk(
                csv::string_view chunk,
                std::shared_ptr<void> owner,
                const ParserChunkOptions& options
            ) {
                this->prepare_chunk(chunk, std::move(owner), options);
                size_t remaining_rows = 0;
                this->parse<false>(remaining_rows);
                return this->finish_parse(options.initial_state);
            }

            ParserChunkResult parse_prepared_prefix(
                ParserDFAState start_state, size_t max_rows, bool source_exhausted
            ) {
                if (max_rows != 0) {
                    this->parse<true>(max_rows);
                    if (source_exhausted && max_rows != 0) {
                        this->finish_eof();
                    }
                }
                return this->finish_parse(start_state);
            }

            ParserDFAState current_dfa_state() const noexcept {
                return ParserDFAState{ this->quote_escape_, this->pending_quote_, this->pending_linefeed_ };
            }

            ParserChunkResult finish_parse(ParserDFAState start_state) {
                this->ending_state_ = this->current_dfa_state();
                this->initial_state_ = this->ending_state_.pending_linefeed
                    ? this->ending_state_
                    : ParserDFAState{};
                return ParserChunkResult(start_state, this->ending_state_, this->row_start_, this->first_row_raw_end_);
            }
        };

        template<typename Sink = RowCollection, bool EagerClassify = false, typename ParsePolicy = PermissiveParsePolicy>
        using CSVParserCore = CSVScanner<CSVRowOutput<Sink, EagerClassify, ParsePolicy>>;
    }
}
