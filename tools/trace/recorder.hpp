#pragma once
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

// Forced into every translation unit of the standalone recorder only.
#define CSV_TRACE_CAPTURE(method, ...) csv_trace::recorder.method({__FILE__, __LINE__}, __VA_ARGS__)

namespace csv_trace {
    struct Site {
        const char* file;
        int line;
    };

    struct Event {
        Site site;
        const char* kind;
        size_t start, end, row, column, window, limit;
        std::string detail, state = {};
    };

    // Keep full-width masks as text all the way to BigInt in the browser.
    struct State {
        std::string text;
        template<class T>
        State& add(const char* name, T value) {
            text += std::string(" ") + name + "=" + std::to_string(value);
            return *this;
        }
        State& add(const char* name, bool value) {
            text += std::string(" ") + name + (value ? "=true" : "=false");
            return *this;
        }
    };

    inline std::string sample(const char* text, size_t length) {
        const char* digits = "0123456789abcdef";
        std::string encoded;
        for (size_t i = 0; i < length && i < 160; ++i) {
            unsigned char byte = text[i];
            encoded += digits[byte >> 4];
            encoded += digits[byte & 15];
        }
        return encoded;
    }

    struct Recorder {
        size_t cap = 0, page = 0, width = 0;
        static constexpr size_t page_size = 256;
        std::vector<Event> events, index;
        size_t rows = 0, published = 0, blocks = 0, reuses = 0, fallbacks = 0, skipped = 0;
        size_t header_bytes = 0, prefix = 0, startup = 0, ordinary = 0, rejected = 0;
        size_t block_bytes = 0, typed = 0, consumed = 0;
        size_t window = 0, limit = 0, base = 0, begin_row = 0, restart = 0, search = 0;
        size_t first_block = 0, rejected_row = 0;
        bool row_mode = false, active = false, resumed = false, truncated = false;
        const char* reason = nullptr;
        Site decision{}, transfer{};
        size_t column = 0, typed_column = 0;
        bool in_run = false, heading_now = false, was_quoted = false;
        size_t pending = size_t(-1), scanner_window = 0;
        State context, scalar_dispatch;
        std::string evidence;

        void emit(Site site, const char* kind, size_t start, size_t end,
            size_t col = 0, std::string detail = {}, State state = {}) {
            if (events.size() >= cap) {
                truncated = true;
                return;
            }
            const auto row = heading_now ? 0 : rows + 1;
            events.push_back({site, kind, start, end, row, col, window, limit,
                std::move(detail), std::move(state.text)});
        }

        void advance(size_t offset, size_t count) {
            if (offset != consumed) throw std::logic_error("Noncontiguous driver offsets");
            consumed += count;
        }

        void bom(Site site, size_t skip) {
            advance(0, skip);
            prefix += skip;
            window = limit = skip;
            heading_now = true;
            emit(site, "prefix", 0, skip, 0, {}, State{}.add("skip", skip));
            heading_now = false;
        }

        void heading(Site site, size_t offset, size_t size, size_t skip) {
            active = heading_now = true;
            window = offset + skip;
            limit = offset + size;
            if (skip) emit(site, "prefix", offset, window, 0, {}, State{}.add("skip", skip));
        }

        void header(Site site, size_t offset, size_t skip, size_t count) {
            active = heading_now = false;
            window = offset;
            limit = offset + count;
            advance(offset, count);
            prefix += skip;
            header_bytes += count - skip;
            emit(site, "header", offset, consumed, 0, {}, State{}.add("result.complete_prefix_length", count));
        }

        void attempt(Site site, size_t offset, size_t size) {
            scanner_window = window;
            window = offset;
            limit = offset + size;
            typed_column = 0;
            emit(site, "attempt", offset, offset, 0, {}, State{}.add("window_.offset", offset).add("window_.bytes.size()", size));
        }

        template<class Cursor>
        void typed_span(Site site, const Cursor& cursor, const char* kind, const char* a, const char* b) {
            if (!cursor.strings || events.size() >= cap) return;
            const auto origin = cursor.strings->bytes.data();
            State s;
            s.add("pos", cursor.pos - origin).add("end", cursor.end - origin);
            emit(site, kind, window + (a - origin), window + (b - origin), typed_column, {}, s);
            if (std::string(kind) == "separator") ++typed_column;
        }

        void dense(Site site, size_t offset, size_t count) {
            if (!count) {
                emit(site, "retry", offset, offset, 0, {}, State{}.add("consumed", count));
                window = scanner_window;
                return;
            }
            window = begin_row = offset;
            limit = offset + count;
            advance(offset, count);
            typed += count;
            emit(site, "dense", offset, consumed, 0, {}, State{}.add("consumed", count));
            ++rows;
        }

        void begin(Site site, size_t offset, size_t size, size_t skip, bool resume, bool pack = false) {
            row_mode = pack;
            first_block = 0;
            active = true;
            resumed = resume;
            reason = nullptr;
            prefix += skip;
            advance(offset, skip);
            begin_row = restart = consumed;
            if (!resume) window = consumed;
            limit = offset + size;
            if (skip) emit(site, "prefix", offset, consumed, 0, {}, State{}.add("skip", skip));
            emit(site, pack ? "window" : resume ? "resume" : "startup", consumed, consumed, 0, {},
                State{}.add("window.offset", offset).add("window.bytes.size()", size));
        }

        template<class Quote, class Budget>
        State block(size_t offset, size_t start, size_t row_start, size_t field_count,
            const Quote& q, bool lf, const Budget* budget) const {
            State s;
            if (events.size() >= cap) return s;
            s.add("base", offset).add("start", start).add("row_start", row_start).add("field_count", field_count)
                .add("state.inside", q.inside).add("state.previous_close", q.previous_close)
                .add("state.previous_special", q.previous_special).add("pending_linefeed", lf);
            if (budget) {
                auto cursor = budget->cursor;
                s.add("budget->remaining", budget->remaining).add("cursor->width", cursor->width);
                if (cursor->width) s.add("cursor->base", cursor->base).add("cursor->separators", cursor->separators);
            }
            return s;
        }

        State bits(State s, uint64_t separators, uint64_t doubled, uint64_t quoted_ends,
            uint64_t lines, uint64_t crlf) const {
            if (events.size() < cap)
                s.add("separators", separators).add("doubled", doubled).add("quoted_ends", quoted_ends)
                    .add("lines", lines).add("crlf", crlf);
            return s;
        }

        void load(Site site, size_t offset, uint64_t quotes, bool inside, State s) {
            if (!first_block) first_block = window + offset;
            ++blocks;
            base = window + offset;
            evidence = std::to_string(base) + " " + std::to_string(quotes) + " " + std::to_string(inside);
            context = s.add("quotes", quotes);
            emit(site, "load", base, base + width, 0, evidence, context);
        }

        void special(Site site, uint64_t bits) {
            evidence += " " + std::to_string(bits);
            emit(site, "candidates", base, base + width, 0, evidence, context.add("special", bits));
        }

        void parity(Site site, uint64_t bits) {
            evidence += " " + std::to_string(bits);
            emit(site, "parity", base, base + width, 0, evidence, context.add("quoted", bits));
        }

        void masks(Site site, uint64_t separators, uint64_t doubled, uint64_t lines, uint64_t crlf,
            uint64_t quoted_ends, State s) {
            if (events.size() < cap)
                emit(site, "masks", base, base + width, 0, std::to_string(separators) + " " +
                    std::to_string(doubled) + " " + std::to_string(lines) + " " + std::to_string(crlf),
                    bits(s, separators, doubled, quoted_ends, lines, crlf));
        }

        void boundary(Site site, size_t end, size_t field, State s, uint64_t separators, uint64_t doubled,
            uint64_t quoted_ends, uint64_t lines, uint64_t crlf, uint64_t mark) {
            emit(site, "boundary", window + end, window + end + 1 + bool(crlf & mark), field,
                std::to_string(separators), bits(s, separators, doubled, quoted_ends, lines, crlf));
        }

        void pause(Site site, size_t end, size_t next, uint64_t remaining, State s,
            uint64_t doubled, uint64_t quoted_ends, uint64_t lines, uint64_t crlf) {
            emit(site, "pause", window + end, window + next, 0, std::to_string(remaining),
                bits(s, remaining, doubled, quoted_ends, lines, crlf));
        }

        void reuse(Site site, size_t offset, size_t next, uint64_t remaining, State s,
            uint64_t doubled, uint64_t quoted_ends, uint64_t lines, uint64_t crlf) {
            base = window + offset;
            ++reuses;
            emit(site, "reuse", window + next, base + width, 0, std::to_string(remaining),
                bits(s, remaining, doubled, quoted_ends, lines, crlf));
        }

        void reject(Site site, size_t start, size_t field, const char* why) {
            rejected_row = rows + 1;
            reason = why;
            column = field;
            decision = site;
            emit(site, "reject", window + start, base + width, field, reason, context);
        }

        template<class Scanner>
        void handoff(Site site, const Scanner& s, bool tail) {
            transfer = site;
            restart = window + s.data_pos_;
            if (tail || (row_mode && restart < limit))
                emit(site, reason ? "fallback" : "tail", restart, restart, s.field_count_, {}, registers(s));
        }

        void finish(Site, size_t count) {
            active = false;
            advance(begin_row, count);
            // A short window can be retried from its first record. Credit
            // only the prefix the driver actually removes from the input.
            const size_t boundary = (std::min)(restart, consumed);
            if (row_mode && !first_block) {
                startup += count;
                return;
            }
            const auto start = row_mode ? (std::min)(boundary, first_block) : begin_row;
            startup += start - begin_row;
            block_bytes += boundary - start;
            if (reason) {
                rejected += consumed - boundary;
                if (fallbacks++ / page_size == page)
                    index.push_back({decision, "reject", restart, (std::max)(restart, consumed),
                        rejected_row, column, window, limit, evidence + "|" + reason + "|" +
                        transfer.file + "|" + std::to_string(transfer.line)});
            } else if (resumed || row_mode) ordinary += consumed - boundary;
            else startup += count;
            if (count && !row_mode) ++rows;
        }

        void packed(Site site, size_t start, size_t end, size_t fields, const char* record, size_t size) {
            if (!active || !row_mode) return;
            if (events.size() < cap)
                emit(site, "packed", window + start, window + end, fields, sample(record, size), State{}.add("width", fields).add("size", size));
            else truncated = true;
            ++rows;
        }

        void read(Site site, size_t offset, size_t fields) {
            ++published;
            emit(site, "read", offset, offset, fields, {}, State{}.add("row.byte_offset()", offset).add("row.size()", fields));
            if (!truncated) events.back().row = published;
        }

        template<class Scanner>
        State registers(const Scanner& s) const {
            State v;
            if (events.size() >= cap) return v;
            v.add("data_pos_", s.data_pos_).add("row_start_", s.row_start_).add("field_start_", s.field_start_)
                .add("field_length_", s.field_length_).add("field_count_", s.field_count_)
                .add("quote_escape_", s.quote_escape_).add("field_has_double_quote_", s.field_has_double_quote_)
                .add("pending_quote_", s.pending_quote_).add("pending_linefeed_", s.pending_linefeed_);
            return v;
        }

        template<class Scanner, class Flag>
        State dfa(const Scanner& s, Flag raw, Flag effective) {
            auto v = registers(s);
            v.add("byte", static_cast<unsigned char>(s.bytes_[s.data_pos_]));
            const auto name = [](Flag f) {
                switch (f) {
                case Flag::QUOTE_ESCAPE_QUOTE: return "QUOTE_ESCAPE_QUOTE";
                case Flag::QUOTE: return "QUOTE";
                case Flag::NOT_SPECIAL: return "NOT_SPECIAL";
                case Flag::DELIMITER: return "DELIMITER";
                case Flag::CARRIAGE_RETURN: return "CARRIAGE_RETURN";
                case Flag::NEWLINE: return "NEWLINE";
                default: throw std::logic_error("Unknown parse flag");
                }
            };
            v.text += std::string(" raw=") + name(raw) + " effective=" + name(effective);
            return v;
        }

        // Observe the next native cursor instead of predicting lookahead.
        template<class Scanner>
        void complete(const Scanner& s) {
            if (pending == size_t(-1)) return;
            auto& e = events[pending];
            pending = size_t(-1);
            e.end = window + s.data_pos_;
            if (e.end == e.start) e.kind = "pending";
            else if (s.pending_linefeed_) e.kind = "pendingCR";
            else if (e.end == e.start + 2)
                e.kind = std::string(e.kind) == "quote" ? "escape" : "crlf";
            else if (std::string(e.kind) == "quote")
                e.kind = s.quote_escape_ == was_quoted ? "literal" : s.quote_escape_ ? "open" : "close";
        }

        template<class Scanner, class Flag>
        void dispatch(Site site, const Scanner& s, Flag raw, Flag effective) {
            if (!active) return;
            complete(s);
            if (events.size() >= cap) { truncated = true; return; }
            const auto pos = window + s.data_pos_;
            if (in_run) {
                if (effective == Flag::NOT_SPECIAL)
                    emit(site, "ordinary", pos, pos + 1, s.field_count_, {}, dfa(s, raw, effective));
                return;
            }
            if (effective == Flag::NOT_SPECIAL) {
                scalar_dispatch = dfa(s, raw, effective);
                return;
            }
            was_quoted = s.quote_escape_;
            pending = events.size();
            const char* kind = effective == Flag::DELIMITER ? "delimiter" :
                effective >= Flag::DELIMITER ? "newline" : "quote";
            emit(site, kind, pos, pos + 1, s.field_count_, {}, dfa(s, raw, effective));
        }

        template<class Scanner>
        void eof(Site site, const Scanner& s) {
            if (!active || events.size() >= cap) return;
            const auto raw = s.parse_flag(s.bytes_[s.data_pos_]);
            emit(site, "eof", window + s.data_pos_, window + s.bytes_.size(), s.field_count_, {},
                dfa(s, raw, quote_escape_flag(raw, s.quote_escape_)));
        }

        template<class Scanner>
        void scan(Site site, const Scanner& s) {
            if (!active) return;
            search = s.data_pos_ + 1;
            scalar_dispatch = {};
            in_run = true;
            if (events.size() < cap) {
                const auto raw = s.parse_flag(s.bytes_[s.data_pos_]);
                emit(site, "scan", window + s.data_pos_, window + search, s.field_count_, {},
                    dfa(s, raw, quote_escape_flag(raw, s.quote_escape_)));
            }
        }

        template<class Scanner>
        void skip(Site site, const Scanner& s) {
            if (!active || s.data_pos_ <= search) return;
            skipped += s.data_pos_ - search;
            if (events.size() < cap)
                emit(site, "skip", window + search, window + s.data_pos_, s.field_count_, {},
                    registers(s).add("structural_masks_.block_end", s.structural_masks_.block_end));
        }

        template<class Writer>
        void commit(Site site, const Writer& w, size_t pos, size_t i, size_t length, size_t n) {
            if (!active || events.size() >= cap) return;
            const size_t used = w.next_ - w.payload_;
            emit(site, "commit", window + pos, window + pos + length, i, {},
                State{}.add("i", i).add("length", n).add("reserved_", w.reserved_).add("used", used)
                    .add("used-length", used - n).add("next_-record_", w.next_ - w.record_).add("room(next_)", w.room(w.next_)));
        }

        void separator(Site site, size_t pos, size_t field, size_t slot) {
            emit(site, "advance", window + pos, window + pos + 1, field, {}, State{}.add("slot_", slot).add("column", field));
        }

        void field(Site site, size_t pos, size_t field, size_t length, const std::vector<size_t>& columns) {
            if (!std::binary_search(columns.begin(), columns.end(), field))
                emit(site, "ignore", window + pos, window + pos + length, field, {}, State{}.add("column", field).add("length", length));
        }

        void value(Site site, const char* kind, size_t pos, size_t field,
            const char* data, size_t length, size_t slot, size_t input_length = 0) {
            // Decoding can turn two input quotes into one output byte.
            if (events.size() >= cap) { truncated = true; return; }
            const bool number = std::string(kind) == "number";
            State s;
            if (number) std::swap(s, scalar_dispatch);
            s.add("slot_", slot).add("column", field);
            if (number) s.add("next-start", length);
            else s.add("length", input_length).add("field.size()", length);
            emit(site, kind, window + pos, window + pos + (number ? length : input_length),
                field, sample(data, length), s);
        }

        void stage(Site site, size_t start, size_t end, size_t fields) {
            emit(site, "stage", window + start, window + end, fields, {},
                State{}.add("start", start).add("end", end).add("width", fields));
        }

        void failure(Site site) {
            emit(site, "error", begin_row, consumed);
            if (!truncated && rows > published) events.back().row = rows;
        }

        void publish(Site site, int id, const char* text, size_t size) {
            ++published;
            if (events.size() >= cap) { truncated = true; return; }
            emit(site, "publish", begin_row, consumed, 0, std::to_string(id) + " " + sample(text, size),
                State{}.add("entry.id", id).add("entry.name.size()", size));
            events.back().row = rows;
        }

        void write(const char* backend, uint64_t digest, const std::string& error) {
            std::cout << backend << ' ' << width << ' ' << blocks << ' ' << reuses << ' '
                      << published << ' ' << fallbacks << ' ' << skipped << ' ' << truncated << ' '
                      << consumed << ' ' << digest << ' ' << sample(error.data(), error.size()) << '\n';
            std::cout << block_bytes << ' ' << rejected << ' ' << startup << ' ' << ordinary << ' '
                      << typed << ' ' << header_bytes << ' ' << prefix << '\n';
            for (const auto* list : {&events, &index}) {
                for (const auto& e : *list)
                    std::cout << (list == &events ? "E" : "F") << '\t' << e.site.file << '\t' << e.site.line
                              << '\t' << e.kind << '\t' << e.start << '\t' << e.end << '\t' << e.row
                              << '\t' << e.column << '\t' << e.window << '\t' << e.limit << '\t' << e.state << '\t' << e.detail << '\n';
            }
        }
    };
    inline Recorder recorder;
}
