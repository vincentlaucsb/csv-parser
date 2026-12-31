#pragma once

#include "scan.hpp"

#if CSV_SIMD_ENABLED
namespace csv { namespace internals { namespace simd {
    constexpr size_t last_bit = scan_width - 1;

    // Prefix XOR marks the bytes inside a quoted field. The caller
    // supplies the initial quote state from the preceding pair of lanes.
    CSV_FORCE_INLINE Mask quote_parity(Mask mask) noexcept {
        mask ^= mask << 1;
        mask ^= mask << 2;
        mask ^= mask << 4;
        mask ^= mask << 8;
        mask ^= mask << 16;
#if defined(CSV_SIMD_AVX2)
        mask ^= mask << 32;
#endif
        return mask;
    }

    struct QuoteState {
        bool inside = false;
        bool previous_close = false;
        bool previous_special = true;

        // Validate before emitting any boundary in these lanes. Inside
        // a conventional quoted field each adjacent close/open pair
        // represents one doubled quote. Literal quotes need the DFA.
        CSV_FORCE_INLINE bool boundaries(
            Mask special, Mask quotes, Mask& separators, Mask& doubled
        ) noexcept {
            separators = special;
            doubled = 0;
            // The caller skips quoted text containing no quotes.
            if (quotes || previous_close) {
                const auto quoted = quote_parity(quotes) ^ (Mask{0} - inside);
#ifdef CSV_TRACE_CAPTURE
                CSV_TRACE_CAPTURE(parity, quoted);
#endif
                const auto opens = quotes & quoted;
                const auto closes = quotes & ~quoted;
                if ((opens & ~((special << 1) | Mask(previous_special))) ||
                    (closes & ~(special >> 1) & (~Mask{0} >> 1)) ||
                    (previous_close && !(special & 1))) return false;
                doubled = opens & ((closes << 1) | Mask(previous_close));
                separators &= ~(quoted | quotes);
                inside = (quoted >> last_bit) != 0;
                previous_close = (closes >> last_bit) != 0;
            }
            previous_special = (special >> last_bit) != 0;
            return true;
        }
    };

    struct BlockResult {
        size_t next;
        size_t row_start;
        size_t field_count;
        bool pending_linefeed;
    };

#ifdef CSV_EXPERIMENTAL_RESUME
    // These masks describe the rest of a validated block. State is the
    // parity at its far end. The scanner owns the next logical row offset.
    struct BlockCursor {
        size_t base;
        QuoteState state;
        Mask separators, doubled, quoted_ends, lines, crlf;
        bool pending_linefeed;
        bool valid;
    };

    template<class Output>
    CSV_FORCE_INLINE bool stage_plain_row(Output&, size_t, Mask, size_t&) { return false; }
#endif

    class BlockParser {
    public:
        BlockParser(const ParseFlagMap& flags, const SentinelVecs& sentinels) noexcept
            : sentinels_(sentinels),
              quote_mask_(flags[flags.quote] == ParseFlags::QUOTE ? ~std::uint64_t{0} : 0),
              join_crlf_(flags['\n'] == ParseFlags::NEWLINE) {}

        // Start on a record boundary and publish only complete fields.
        // Return the row state at the first uncommitted field, even when
        // that field began in an earlier span of text.
#ifdef CSV_EXPERIMENTAL_RESUME
        template<bool Bounded = false, class OutputPolicy>
        BlockResult parse(csv::string_view bytes, size_t start, OutputPolicy& output,
            BlockCursor* cursor = nullptr, size_t* raw_end = nullptr) const {
#else
        template<class OutputPolicy>
        BlockResult parse(csv::string_view bytes, size_t start, OutputPolicy& output) const {
#endif
            size_t row_start = start;
            size_t field_count = 0;
            const char* data = bytes.data();
            const size_t size = bytes.size();

            // Snapshot the broadcasts once. Publishing fields can otherwise
            // force a reload through the scanner after each call.
#ifdef CSV_EXPERIMENTAL_RESUME
            // A bounded call often consumes just the saved separators.
            // Avoid copying all four broadcasts before looking at them.
            typename std::conditional<Bounded, const SentinelVecs&, const SentinelVecs>::type sentinels = sentinels_;
#else
            const auto sentinels = sentinels_;
#endif
            const auto quote_mask = static_cast<Mask>(quote_mask_);
            QuoteState state;
            bool carried_escape = false;
            bool pending_linefeed = false;
#ifdef CSV_EXPERIMENTAL_RESUME
            const bool resume = Bounded && cursor->valid;
            size_t base = resume ? cursor->base : start;
            for (; size - base >= scan_width; base += scan_width) {
                Mask separators, doubled, quoted_ends, lines, crlf;
                if (Bounded && cursor->valid) {
                    cursor->valid = false;
                    state = cursor->state;
                    separators = cursor->separators;
                    doubled = cursor->doubled;
                    quoted_ends = cursor->quoted_ends;
                    lines = cursor->lines;
                    crlf = cursor->crlf;
                    pending_linefeed = cursor->pending_linefeed;
#ifdef CSV_TRACE_CAPTURE
                    CSV_TRACE_CAPTURE(reuse, base, start, separators);
#endif
                } else {
#else
            for (size_t base = start; size - base >= scan_width; base += scan_width) {
#endif
                const auto low = load_lane(data + base);
                const auto high = load_lane(data + base + SIMD_BLOCK_SIZE);
                const auto low_quotes = matches(low, sentinels.v_quote);
                const auto high_quotes = matches(high, sentinels.v_quote);
                // With quoting disabled the quote sentinel repeats the
                // delimiter. In quoted text only a quote can end the run.
                const auto quotes = pair_bits(low_quotes, high_quotes) & quote_mask;
#ifdef CSV_TRACE_CAPTURE
                CSV_TRACE_CAPTURE(load, base, quotes, state.inside);
#endif
                if (state.inside && !quotes) continue;

                const auto left = classify(low, low_quotes, sentinels);
                const auto right = classify(high, high_quotes, sentinels);
                const auto special = pair_bits(left.special, right.special);
#ifdef CSV_TRACE_CAPTURE
                CSV_TRACE_CAPTURE(special, special);
#endif
                if (!special) {
                    // Ordinary text after a closing quote requires the DFA.
#ifdef CSV_TRACE_CAPTURE
                    if (state.previous_close)
                        CSV_TRACE_CAPTURE(reject, start, field_count, "Text after a closing quote");
#endif
                    if (state.previous_close) return {start, row_start, field_count, false};
                    state.previous_special = false;
                    continue;
                }

                // A validated quoted field closes just before its separator,
                // including when the closing quote ended the preceding lane.
#ifdef CSV_EXPERIMENTAL_RESUME
                quoted_ends = (quotes << 1) | Mask(state.previous_close);
#else
                const auto quoted_ends = (quotes << 1) | Mask(state.previous_close);
                Mask separators, doubled;
#endif
                if (!state.boundaries(special, quotes, separators, doubled))
#ifdef CSV_TRACE_CAPTURE
                {
                    CSV_TRACE_CAPTURE(reject, start, field_count, "Ambiguous quote placement");
                    return {start, row_start, field_count, false};
                }
#else
                    return {start, row_start, field_count, false};
#endif
                if (!separators) {
                    carried_escape = carried_escape || doubled != 0;
                    continue;
                }

                // Only extract line masks when a field ends here. A CR in
                // the last position needs one byte of lookahead, or a
                // pending LF check when it also ends the source window.
                const auto carriage_returns = pair_bits(left.cr, right.cr);
                const auto linefeeds = pair_bits(left.lf, right.lf);
#ifdef CSV_EXPERIMENTAL_RESUME
                lines = carriage_returns | linefeeds;
                const auto cr = carriage_returns & separators;
                crlf = cr & ((linefeeds & separators) >> 1);
#else
                const auto lines = carriage_returns | linefeeds;
                const auto cr = carriage_returns & separators;
                auto crlf = cr & ((linefeeds & separators) >> 1);
#endif
                if (cr >> last_bit) {
                    if (base + scan_width == size) pending_linefeed = true;
                    else if (join_crlf_ && data[base + scan_width] == '\n')
                        crlf |= Mask{1} << last_bit;
                }
                // A leading LF may already belong to the preceding CR.
                separators &= ~((crlf << 1) | Mask(start > base));
                // A doubled quote in an unfinished field belongs to the
                // first separator, even at bit zero.
                doubled |= Mask(carried_escape);
#ifdef CSV_TRACE_CAPTURE
                CSV_TRACE_CAPTURE(masks, separators, doubled, lines, crlf);
#endif
#ifdef CSV_EXPERIMENTAL_RESUME
                }
                // With a complete unquoted record, the binding can stage
                // its selected fields with a single call. A lone low
                // bit means a blank line, which has no fields.
                const Mask endings = lines & separators;
                if (Bounded && endings && !field_count && start >= base) {
                    const auto last = endings & (Mask{0} - endings);
                    const auto fields = separators & (last | (last - 1));
                    const auto relative = fields >> (start - base);
                    if (!(quoted_ends & fields) && relative != 1 &&
                        stage_plain_row(output, start, relative, field_count)) {
                        const auto end = base + first_mask_bit(last);
                        const auto next = end + 1 + ((crlf & last) != 0);
                        output.end_row(row_start, end, field_count);
                        return suspend(cursor, raw_end, end, next, size,
                            {base, state, separators & ~fields, doubled, quoted_ends,
                                lines, crlf, pending_linefeed, true});
                    }
                }
#endif
                while (separators) {
                    const auto bit = first_mask_bit(separators);
                    const auto end = base + bit;
                    const auto through = separators ^ (separators - 1);
                    const auto mark = separators & (Mask{0} - separators);
                    size_t next = end + 1;
                    const bool ends_row = (lines & mark) != 0;
                    if (start != end) {
                        const size_t strip = (quoted_ends & mark) != 0;
                        // BoundOutput may stage several consecutive scalars.
                        // Its slot advances, so later span callbacks skip
                        // them. Keep the structural cursor independent.
                        if (!strip) {
                            size_t column = field_count, position = start;
                            output.try_scalar(column, position);
                        }
                        output.push_field(row_start, field_count, start - row_start + strip,
                            end - start - 2 * strip, (doubled & through) != 0);
                        ++field_count;
                    } else if (!ends_row || field_count) {
                        // An empty physical line has no fields. Other unquoted
                        // empties have zero offset and length in the DFA.
                        output.push_field(row_start, field_count, 0, 0, false);
                        ++field_count;
                    }
                    if (ends_row) {
                        next += (crlf & mark) != 0;
                        output.end_row(row_start, end, field_count);
                        row_start = next;
                        field_count = 0;
                    }
                    start = next;
                    separators &= separators - 1;
                    doubled &= ~through;
#ifdef CSV_EXPERIMENTAL_RESUME
                    if (Bounded && ends_row) {
                        return suspend(cursor, raw_end, end, next, size,
                            {base, state, separators, doubled, quoted_ends,
                                lines, crlf, pending_linefeed, true});
                    }
#endif
                }
                carried_escape = doubled != 0;
            }
            return {start, row_start, field_count, pending_linefeed};
        }

    private:
#ifdef CSV_EXPERIMENTAL_RESUME
        static CSV_FORCE_INLINE BlockResult suspend(BlockCursor* cursor, size_t* raw_end,
            size_t end, size_t next, size_t size, const BlockCursor& rest) {
            *raw_end = end;
#ifdef CSV_TRACE_CAPTURE
            CSV_TRACE_CAPTURE(pause, end, next, rest.separators);
#endif
            if (next < rest.base + scan_width) *cursor = rest;
            return {next, next, 0, rest.pending_linefeed && next == size};
        }
#endif
        const SentinelVecs& sentinels_;
        std::uint64_t quote_mask_;
        bool join_crlf_;
    };
}}}
#endif
