#pragma once

#include "scan.hpp"

namespace csv { namespace internals { namespace simd {
#if CSV_SIMD_ENABLED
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
#endif
    /// Quote context carried across the boundary between two blocks.
    struct QuoteState {
        bool inside = false;          ///< The next byte belongs to a quoted field.
        bool previous_close = false;  ///< A closing quote may be doubled by the next byte.
        bool previous_special = true; ///< The preceding byte permits an opening quote.

#if CSV_SIMD_ENABLED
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
#endif
    };

    /// Saved block masks use a fixed layout even when the library and
    /// consumer compile with different SIMD settings.
    struct BlockCursor {
        size_t base;             ///< Block offset in the current input window.
        QuoteState state;        ///< Quote context at the far end of the block.
        bool pending_linefeed;   ///< The window ends in a CR that may precede LF.
        std::uint8_t width;      ///< Bytes classified together, or zero if invalid.
        std::uint64_t separators;  ///< Unconsumed field and record boundaries.
        std::uint64_t doubled;     ///< Escaped quotes in remaining fields.
        std::uint64_t quoted_ends; ///< Separators immediately after a closing quote.
        std::uint64_t lines;       ///< CR and LF positions before quote filtering.
        std::uint64_t crlf;        ///< CR positions where the LF is consumed too.
    };

#if CSV_SIMD_ENABLED
    struct BlockResult {
        size_t next;
        size_t row_start;
        size_t field_count;
        bool pending_linefeed;
    };

    struct BlockBudget {
        BlockCursor* cursor;
        size_t& remaining;
        size_t& first_end;
    };

    class BlockParser {
    public:
        BlockParser(const ParseFlagMap& flags, const SentinelVecs& sentinels) noexcept
            : sentinels_(sentinels),
              quote_mask_(flags[flags.quote] == ParseFlags::QUOTE ? ~std::uint64_t{0} : 0),
              join_crlf_(flags['\n'] == ParseFlags::NEWLINE) {}

        // Start on a record boundary and publish only complete fields.
        // Return the row state at the first uncommitted field, even when
        // that field began in an earlier span of text.
        template<bool Bounded = false, class OutputPolicy>
        BlockResult parse(csv::string_view bytes, size_t start, OutputPolicy& output,
            BlockBudget* budget = nullptr) const {
            size_t row_start = start;
            size_t field_count = 0;
            const char* data = bytes.data();
            const size_t size = bytes.size();

            // Snapshot the broadcasts once. Publishing fields can otherwise
            // force a reload through the scanner after each call.
            const auto sentinels = sentinels_;
            const auto quote_mask = static_cast<Mask>(quote_mask_);
            QuoteState state;
            bool carried_escape = false;
            bool pending_linefeed = false;
            auto* cursor = Bounded ? budget->cursor : nullptr;
            bool resume = Bounded && cursor->width == scan_width;
            if (Bounded) cursor->width = 0;
            size_t base = resume ? cursor->base : start;
            for (; size - base >= scan_width; base += scan_width) {
                Mask separators, doubled, quoted_ends, lines, crlf;
#ifdef CSV_TRACE_CAPTURE
                const auto snapshot = [&] {
                    return csv_trace::recorder.block(base, start, row_start, field_count, state,
                        pending_linefeed, Bounded ? budget : nullptr);
                };
#endif
                if (resume) {
                    resume = false;
                    state = cursor->state;
                    separators = static_cast<Mask>(cursor->separators);
                    doubled = static_cast<Mask>(cursor->doubled);
                    quoted_ends = static_cast<Mask>(cursor->quoted_ends);
                    lines = static_cast<Mask>(cursor->lines);
                    crlf = static_cast<Mask>(cursor->crlf);
                    pending_linefeed = cursor->pending_linefeed;
#ifdef CSV_TRACE_CAPTURE
                    CSV_TRACE_CAPTURE(reuse, base, start, separators, snapshot(), doubled, quoted_ends, lines, crlf);
#endif
                } else {
                    const auto low = load_lane(data + base);
                    const auto high = load_lane(data + base + SIMD_BLOCK_SIZE);
                    const auto low_quotes = matches(low, sentinels.v_quote);
                    const auto high_quotes = matches(high, sentinels.v_quote);
                    // With quoting disabled the quote sentinel repeats the
                    // delimiter. In quoted text only a quote can end the run.
                    const auto quotes = pair_bits(low_quotes, high_quotes) & quote_mask;
#ifdef CSV_TRACE_CAPTURE
                    CSV_TRACE_CAPTURE(load, base, quotes, state.inside, snapshot());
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
                    quoted_ends = (quotes << 1) | Mask(state.previous_close);
                    if (!state.boundaries(special, quotes, separators, doubled)) {
#ifdef CSV_TRACE_CAPTURE
                        CSV_TRACE_CAPTURE(reject, start, field_count, "Ambiguous quote placement");
#endif
                        return {start, row_start, field_count, false};
                    }
                    if (!separators) {
                        carried_escape = carried_escape || doubled != 0;
                        continue;
                    }

                    // Only extract line masks when a field ends here. A CR in
                    // the last position needs one byte of lookahead, or a
                    // pending LF check when it also ends the source window.
                    const auto carriage_returns = pair_bits(left.cr, right.cr);
                    const auto linefeeds = pair_bits(left.lf, right.lf);
                    lines = carriage_returns | linefeeds;
                    const auto cr = carriage_returns & separators;
                    crlf = cr & ((linefeeds & separators) >> 1);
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
                    CSV_TRACE_CAPTURE(masks, separators, doubled, lines, crlf, quoted_ends, snapshot());
#endif
                }
                while (separators) {
                    const auto bit = first_mask_bit(separators);
                    const auto end = base + bit;
                    const auto through = separators ^ (separators - 1);
                    const auto mark = separators & (Mask{0} - separators);
                    size_t next = end + 1;
                    const bool ends_row = (lines & mark) != 0;
#ifdef CSV_TRACE_CAPTURE
                    CSV_TRACE_CAPTURE(boundary, end, field_count, snapshot(), separators, doubled, quoted_ends, lines, crlf, mark);
#endif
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
                    if (Bounded && ends_row) {
                        if (budget->first_end == static_cast<size_t>(-1)) budget->first_end = end;
                        if (--budget->remaining == 0) {
                            if (next < base + scan_width) {
                                *cursor = {base, state, pending_linefeed, scan_width,
                                    separators, doubled, quoted_ends, lines, crlf};
                            }
#ifdef CSV_TRACE_CAPTURE
                            CSV_TRACE_CAPTURE(pause, end, next, separators, snapshot(), doubled, quoted_ends, lines, crlf);
#endif
                            return {next, next, 0, pending_linefeed && next == size};
                        }
                    }
                }
                carried_escape = doubled != 0;
            }
            return {start, row_start, field_count, pending_linefeed};
        }

    private:
        const SentinelVecs& sentinels_;
        std::uint64_t quote_mask_;
        bool join_crlf_;
    };
#endif
}}}
