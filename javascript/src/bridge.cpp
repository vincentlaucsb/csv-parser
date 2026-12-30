#include <emscripten.h>
#include <cstring>
#ifdef __wasm_simd128__
#include <wasm_simd128.h>
#endif
#define CLASSIFY_SCALAR_FLOAT_BACKEND_HEADER "fast_float/csv_fast_float_backend.hpp"
#include "internal/parser/core.hpp"
#include "internal/data_type.hpp"
#define CSV_ENABLE_SPECULATIVE_SCAN
#include "internal/speculative/scanner.hpp"
#include "internal/speculative/validator.hpp"
#include "internal/csv_writer.hpp"

#ifndef CSV_JS_BATCH_ROWS
#define CSV_JS_BATCH_ROWS 4096
#endif
static_assert(CSV_JS_BATCH_ROWS > 0, "A scan must consume at least one row");

namespace {
    using namespace csv::internals;
    using csv::string_view;

    // Mirrored in engine.ts. Number and Timestamp use the dense doubles
    // array. Tags starting at DateCandidate keep the original field text.
    enum Tag : uint8_t { Text, Number, True, False, Null, Timestamp, DateCandidate, UnicodeSpace, BigInt, Approximate };
    // Keep these bit assignments in sync with Typing in index.ts.
    enum Typing : unsigned {
        Papa = 1, Numbers = 2, Hex = 4, PreserveZeros = 8, AsBigInt = 16,
        AsNumber = 32, Booleans = 64, Dates = 128, Nulls = 256
    };

    bool space(char c) {
        return c == ' ' || (c >= '\t' && c <= '\r');
    }

    Tag classify_papa(string_view s, std::vector<double>& numbers) {
        if (s.empty()) return Null;
        if (s == "true" || s == "TRUE") return True;
        if (s == "false" || s == "FALSE") return False;
        if (s.size() >= 17 && s[4] == '-' && s[10] == 'T') return DateCandidate;

        while (!s.empty() && space(s.front())) s.remove_prefix(1);
        while (!s.empty() && space(s.back())) s.remove_suffix(1);
        if (s.empty()) return Text;
        // Leave the full ECMAScript whitespace repertoire to JS on this rare path.
        if ((s.front() | s.back()) & 0x80) return UnicodeSpace;
        if ((s.front() < '0' || s.front() > '9') && s.front() != '-' && s.front() != '.') return Text;
        double n = 0;
        const auto end = s.data() + s.size();
        const auto parsed = csv_fast_float_v9::from_chars(s.data(), end, n);
        // Underflow to signed zero is a valid parseFloat result. Overflow and
        // rounding to either endpoint of Papa's open interval stay strings.
        if (parsed.ptr != end || !(std::abs(n) < 0x1p53)) return Text;
        numbers.push_back(n);
        return Number;
    }

    Tag classify_native(string_view s, unsigned flags, std::vector<double>& numbers) {
        using csv::DataType;
        const auto scalar = classify_field_scalar(s);
        switch (scalar.type) {
        case DataType::CSV_NULL: return flags & Nulls ? Null : Text;
        case DataType::CSV_BOOL: return flags & Booleans ? (scalar.boolean ? True : False) : Text;
        case DataType::CSV_TIMESTAMP:
            if (!(flags & Dates)) return Text;
            numbers.push_back(static_cast<double>(scalar.timestamp));
            return Timestamp;
        default: break;
        }
        if (!(flags & Numbers)) return Text;
        // Retain original text on opt-out, including the sign and padding.
        while (!s.empty() && space(s.front())) s.remove_prefix(1);
        const bool negative = !s.empty() && s.front() == '-';
        if (negative || (!s.empty() && s.front() == '+')) s.remove_prefix(1);
        const bool hex = s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X');
        if (hex && !(flags & Hex)) return Text;
        if ((flags & PreserveZeros) && s.size() > 1 && s[0] == '0' && s[1] >= '0' && s[1] <= '9')
            return Text;
        if (scalar.type == DataType::CSV_DOUBLE) {
            numbers.push_back(scalar.floating);
            return Number;
        }
        if (scalar.type >= DataType::CSV_INT8 && scalar.type <= DataType::CSV_INT64) {
            constexpr int64_t limit = int64_t{1} << 53;
            if (scalar.integer > -limit && scalar.integer < limit) {
                numbers.push_back(negative && !scalar.integer ? -0.0 : static_cast<double>(scalar.integer));
                return Number;
            }
        } else if (scalar.type != DataType::CSV_BIGINT) {
            // The native classifier reports hex overflow as text. Validate
            // every digit before opting into conversion beyond int64.
            if (!hex || !(flags & (AsBigInt | AsNumber))) return Text;
            while (space(s.back())) s.remove_suffix(1);
            if (s.find_first_not_of("0123456789abcdefABCDEF", 2) != s.npos || s.size() == 2)
                return Text;
        }
        return flags & AsBigInt ? BigInt : flags & AsNumber ? Approximate : Text;
    }

    struct Batch {
        std::vector<uint32_t> widths, ends;
        std::vector<Tag> tags;
        std::vector<double> numbers;
        std::vector<char> scratch;
        size_t bytes = 0;
        size_t invalid = string_view::npos;
    };

    struct Output {
        using Sink = Batch;
        Batch* batch;
        char* text;
        char quote;
        unsigned typed;
        bool header;
        const ParseFlagMap* flags = nullptr;
        const char* end = nullptr;

        static CSV_FORCE_INLINE size_t try_scalar(size_t, size_t) noexcept { return 0; }
        void set_output(Batch& sink) { batch = &sink; }
        void begin_chunk(string_view input, std::shared_ptr<void>, size_t, const ParseFlagMap& map,
                         const WhitespaceMap&, bool, const ColNamesPtr&) {
            flags = &map;
            end = input.data() + input.size();
        }

        CSV_FORCE_INLINE bool valid_quotes(string_view s, bool doubled) const {
#ifdef __wasm_simd128__
            // Most short fields have no quotes. Mask out following fields and
            // never load past the current slice, even for the last field.
            if (!doubled && s.size() <= 16 && end - s.data() >= 16) {
                const auto matches = wasm_i8x16_eq(wasm_v128_load(s.data()), wasm_i8x16_splat(quote));
                return !(wasm_i8x16_bitmask(matches) & ((1u << s.size()) - 1));
            }
#endif
            for (size_t pos = s.find(quote); pos != s.npos; pos = s.find(quote, pos + 2)) {
                if (!doubled || pos + 1 == s.size() || s[pos + 1] != quote) return false;
            }
            return true;
        }

        CSV_FORCE_INLINE void push_field(size_t row, size_t, size_t start, size_t length, bool doubled) {
            string_view s(text + row + start, length);
            // The native scanner tolerates stray quotes. Validate only the
            // completed field, whose enclosing quotes have already been removed.
            if (!valid_quotes(s, doubled)) {
                batch->invalid = std::min(batch->invalid, row);
                return;
            }
            // A custom quote can itself be a digit or decimal point. Parse
            // the logical field, using scratch to avoid overlapping copies.
            if (doubled) {
                batch->scratch.resize(length);
                length = simd::compact_doubled_quotes(s, batch->scratch.data(), *flags);
                s = string_view(batch->scratch.data(), length);
            }
            Tag tag = Text;
            if (typed && !header)
                tag = typed == Papa ? classify_papa(s, batch->numbers)
                                    : classify_native(s, typed, batch->numbers);
            if (typed) batch->tags.push_back(tag);
            if (length && (tag == Text || tag >= DateCandidate)) {
                // Reclaim the already scanned prefix. Destination never exceeds source.
                std::memmove(text + batch->bytes, s.data(), length);
                batch->bytes += length;
            }
            batch->ends.push_back(batch->bytes);
        }

        CSV_FORCE_INLINE void end_row(size_t row, size_t, size_t width) {
            if (!width) push_field(row, 0, 0, 0, false);
            batch->widths.push_back(width ? width : 1);
            header = false;
        }
    };

    Batch batch;
    struct Result {
        size_t consumed, rows, fields, bytes;
        const uint32_t *widths, *ends;
        const Tag* tags;
        const double* numbers;
        size_t doubles, next;
    } result;

    // Probe only the small overlap between adjacent file slices. The validator
    // needs one discardable entry per record but no actual field values.
    struct Probe {
        using Sink = std::vector<char>;
        Sink* rows = nullptr;
        static CSV_FORCE_INLINE size_t try_scalar(size_t, size_t) noexcept { return 0; }
        void set_output(Sink& sink) { rows = &sink; }
        void begin_chunk(string_view, std::shared_ptr<void>, size_t, const ParseFlagMap&,
                         const WhitespaceMap&, bool, const ColNamesPtr&) {}
        void push_field(size_t, size_t, size_t, size_t, bool) {}
        void end_row(size_t, size_t, size_t) { rows->push_back(0); }
    };

    size_t boundary(string_view bytes, const ParseFlagMap& flags, const ParserDFAState* actual) {
        using namespace speculative;
        CSVScanner<Probe> parser(flags, WhitespaceMap{});
        const auto guess = SpeculativeScanner(flags).speculate(0, 0, bytes);
        auto chunk = parse_and_split_chunk<Probe::Sink>(parser, 0, bytes, {},
            ParserChunkOptions(guess.assumed_start_state), false);
        if (!actual) return chunk.parse_result.complete_prefix_length;
        Probe::Sink sink;
        SpeculativeParseValidator<Probe::Sink, CSVScanner<Probe>, Probe::Sink> validator(parser, sink, *actual);
        return validator.validate_and_release(std::move(chunk)).complete_prefix_length;
    }

    // TextDecoder validates the joined bytes (after transfer for file slices).
    // Still check field boundaries: two invalid fragments could form one valid character.
    template<bool ToBytes>
    bool convert_ends(const uint8_t* text, size_t bytes, uint32_t* ends, size_t count) {
        size_t i = 0, pos = 0, units = 0;
#ifdef __wasm_simd128__
        IF_CONSTEXPR (!ToBytes) {
            // Each continuation byte removes one unit. Four-byte leads add one
            // back for the surrogate pair. Prefix masks handle fields sharing a block.
            for (; pos + 16 <= bytes; pos += 16) {
                const auto block = wasm_v128_load(text + pos);
                const auto cont = wasm_i8x16_bitmask(wasm_i8x16_lt(block, wasm_i8x16_splat(-64)));
                const auto pairs = wasm_i8x16_bitmask(wasm_u8x16_ge(block, wasm_u8x16_splat(0xf0)));
                while (i < count && ends[i] < pos + 16) {
                    const auto n = ends[i] - pos;
                    const auto bit = 1u << n;
                    if (cont & bit) return false;
                    ends[i++] = units + n - __builtin_popcount(cont & (bit - 1))
                        + __builtin_popcount(pairs & (bit - 1));
                }
                units += 16 - __builtin_popcount(cont) + __builtin_popcount(pairs);
            }
            // A block may end inside a character already counted by its lead.
            while (pos < bytes && (text[pos] & 0xc0) == 0x80) ++pos;
        }
#endif
        for (; i < count; ++i) {
            const auto end = ends[i];
            while ((ToBytes ? units : pos) < end) {
                if (pos >= bytes) return false;
                const auto c = text[pos++];
                ++units;
                if (c >= 0xf0) {
                    pos += 3;
                    ++units;
                } else if (c >= 0xe0) pos += 2;
                else if (c >= 0xc0) ++pos;
            }
            if ((ToBytes ? units : pos) != end) return false;
            ends[i] = ToBytes ? pos : units;
        }
        return pos == bytes;
    }

    struct Buffer {
        std::string bytes;
        void write(const char* data, std::streamsize size) { bytes.append(data, size); }
        void flush() {}
    } output;

    // A permutation preserves literal commas/quotes too, even for swapped dialects.
    // Apply its inverse after the shared writer has inserted separators and escapes.
    void translate(char* data, size_t length, char delimiter, char quote, bool inverse) {
        if (delimiter == ',' && quote == '"') return;
        char map[256];
        for (size_t i = 0; i < 256; ++i) map[i] = static_cast<char>(i);
        char second = quote == ',' ? delimiter : quote;
        if (inverse) std::swap(map[delimiter], map[',']);
        std::swap(map[second], map['"']);
        if (!inverse) std::swap(map[delimiter], map[',']);
        for (size_t i = 0; i < length; ++i) data[i] = map[static_cast<unsigned char>(data[i])];
    }
}

extern "C" {
    // Workers cannot use the length of a decoded string to skip ASCII batches.
    EMSCRIPTEN_KEEPALIVE bool worker_offsets(const uint8_t* text, size_t bytes,
                                            uint32_t* ends, size_t count) {
#ifdef __wasm_simd128__
        size_t pos = 0;
        v128_t high = wasm_i8x16_splat(0);
        for (; pos + 16 <= bytes; pos += 16)
            high = wasm_v128_or(high, wasm_v128_load(text + pos));
        if (!wasm_i8x16_bitmask(high)) {
            while (pos < bytes && text[pos] < 128) ++pos;
            if (pos == bytes) return true;
        }
#endif
        return convert_ends<false>(text, bytes, ends, count);
    }

    EMSCRIPTEN_KEEPALIVE size_t predict(const char* data, size_t size, char delimiter, char quote) {
        return boundary({data, size}, make_parse_flags(delimiter, quote), nullptr);
    }

    EMSCRIPTEN_KEEPALIVE bool convert_offsets(const uint8_t* text, size_t bytes,
                                             uint32_t* ends, size_t count, bool to_bytes) {
        return to_bytes ? convert_ends<true>(text, bytes, ends, count)
                        : convert_ends<false>(text, bytes, ends, count);
    }

    EMSCRIPTEN_KEEPALIVE const Result* scan(char* data, size_t size, char delimiter, char quote,
                                           unsigned typed, bool header, size_t overlap) {
        batch.widths.clear();
        batch.ends.clear();
        batch.tags.clear();
        batch.numbers.clear();
        batch.bytes = 0;
        batch.invalid = string_view::npos;
        CSVScanner<Output> scanner(make_parse_flags(delimiter, quote), WhitespaceMap{},
            Output{ &batch, data, quote, typed, header });
        auto chunk = scanner.parse_prefix({data, size}, {}, batch, {}, CSV_JS_BATCH_ROWS, !overlap);
        auto state = chunk.ending_state;
        size_t next = 0;
        if (overlap && (batch.widths.size() < CSV_JS_BATCH_ROWS || chunk.complete_prefix_length == size)) {
            // The next worker guessed its start independently. Supply the true
            // start state to the native validator and retain only complete rows.
            const auto extra = boundary({data + size, overlap}, make_parse_flags(delimiter, quote), &state);
            next = extra ? size + extra : chunk.complete_prefix_length;
            if (chunk.complete_prefix_length < size) {
                size_t fields = 0;
                for (const auto width : batch.widths) fields += width;
                batch.ends.resize(fields);
                batch.bytes = fields ? batch.ends.back() : 0;
            }
        }
        if (batch.invalid < chunk.complete_prefix_length ||
            (!overlap && state.quote_escape && !state.pending_quote)) return nullptr;
        result = {chunk.complete_prefix_length, batch.widths.size(), batch.ends.size(), batch.bytes,
                  batch.widths.data(), batch.ends.data(), batch.tags.data(), batch.numbers.data(),
                  batch.numbers.size(), next};
        return &result;
    }

    EMSCRIPTEN_KEEPALIVE void begin_write() { output.bytes.clear(); }

    EMSCRIPTEN_KEEPALIVE void write_batch(char* data, const uint32_t* ends, const uint32_t* widths,
                                          size_t count, size_t bytes, char delimiter, char quote) {
        translate(data, bytes, delimiter, quote, false);
        const auto base = output.bytes.size();
        std::vector<string_view> row;
        csv::CSVWriter<Buffer> writer(output);
        writer.set_auto_flush(false);
        size_t start = 0, field = 0;
        for (size_t i = 0; i < count; ++i) {
            row.clear();
            for (size_t j = 0; j < widths[i]; ++j) {
                const size_t end = ends[field++];
                row.emplace_back(data + start, end - start);
                start = end;
            }
            writer << row;
        }
        writer.flush();
        // A literal U+FEFF at byte zero would look like a file BOM. If the
        // writer left this field unquoted, its original byte length still
        // gives us the closing quote position in the output.
        if (!base && output.bytes.compare(0, 3, "\xef\xbb\xbf") == 0) {
            output.bytes.insert(ends[0], 1, '"');
            output.bytes.insert(0, 1, '"');
        }
        translate(output.bytes.data() + base, output.bytes.size() - base, delimiter, quote, true);
    }

    EMSCRIPTEN_KEEPALIVE const char* written() { return output.bytes.data(); }
    EMSCRIPTEN_KEEPALIVE size_t written_size() {
        return output.bytes.empty() ? 0 : output.bytes.size() - 1; // omit final LF
    }
}
