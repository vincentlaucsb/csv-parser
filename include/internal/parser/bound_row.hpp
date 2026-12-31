#pragma once

#include "core.hpp"
#include "../memory/quote_arena.hpp"

namespace csv {
    namespace internals {
        struct BoundStringScan;

        namespace parser {
            /** Synchronous callbacks into the binding's typed staging storage. */
            struct BoundRowSink {
                using Read = const char* (*)(void*, const char*, const char*, BoundStringScan*);
                const std::vector<size_t>& columns;
                const Read* readers;
                void* record;
                std::shared_ptr<void>* views;
                void* context;
                void (*begin)(void*);
                void (*field)(void*, size_t slot, csv::string_view);
                void (*row)(void*, size_t width, csv::string_view raw, size_t source_offset);
#if CSV_SIMD_ENABLED && defined(CSV_EXPERIMENTAL_RESUME)
                size_t (*plain)(void*, const char*, size_t, simd::Mask);
#endif
            };

            class BoundOutput {
            public:
                using Sink = BoundRowSink;

                void set_output(Sink& sink) noexcept { sink_ = &sink; }
                void clear_output() noexcept { sink_ = nullptr; }
                Sink& output() noexcept { return *sink_; }

                void begin_chunk(csv::string_view bytes, std::shared_ptr<void> owner, size_t source_start,
                    const ParseFlagMap& parse_flags, const WhitespaceMap& ws_flags,
                    bool has_ws_trimming, const ColNamesPtr&) {
#if CSV_SIMD_ENABLED && defined(CSV_EXPERIMENTAL_RESUME)
                    cursor_.valid = false;
#endif
                    decoded_.reset();
                    source_ = std::move(owner);
                    bytes_ = bytes;
                    source_start_ = source_start;
                    parse_flags_ = &parse_flags;
                    ws_flags_ = has_ws_trimming ? &ws_flags : nullptr;
                    scalars_ = scalar_dialect(parse_flags.delimiter, parse_flags.quote, has_ws_trimming);
                    slot_ = 0;
                    started_ = false;
                }

                // A serial scan can switch from numeric destinations to views
                // without preparing another chunk. Keep stream buffers reusable
                // when no view needs to retain them.
                void resume_views(const std::shared_ptr<void>& owner) {
                    if (!source_) source_ = owner;
                }

                // Consume one selected field at a time. A verified delimiter
                // followed by ordinary text can move directly to the next
                // field. Leave quotes, empty fields and line endings to the
                // DFA. On failure, pos still points at the current field.
                CSV_FORCE_INLINE size_t try_scalar(size_t& column, size_t& pos) noexcept {
                    if (!scalars_ || !selected(column)) return 0;
                    const auto& sink = *sink_;
                    const char* start = bytes_.data() + pos;
                    const char* end = bytes_.data() + bytes_.size();
                    begin_row();
                    do {
                        const auto read = sink.readers[slot_];
                        if (!read) break;
                        const char* next = read(sink.record, start, end, nullptr);
                        if (!next) break;
                        const auto boundary = next == end ? ParseFlags::NEWLINE : (*parse_flags_)[*next];
                        if (boundary < ParseFlags::DELIMITER) break;
#ifdef CSV_TRACE_CAPTURE
                        CSV_TRACE_CAPTURE(value, "number", start - bytes_.data(), column, start, next - start);
#endif
                        ++slot_;
                        if (boundary != ParseFlags::DELIMITER || next + 1 == end ||
                            (*parse_flags_)[next[1]] != ParseFlags::NOT_SPECIAL)
                            return static_cast<size_t>(next - start);
                        ++column;
                        start = next + 1;
                        pos = static_cast<size_t>(start - bytes_.data());
                    } while (selected(column));
                    return 0;
                }

                void push_field(size_t row_start, size_t column, size_t start, size_t length, bool doubled) {
#ifdef CSV_TRACE_CAPTURE
                    CSV_TRACE_CAPTURE(field, row_start + start, column, length, sink_->columns);
#endif
                    if (!selected(column)) return;
                    begin_row();
                    auto field = bytes_.substr(row_start + start, length);
                    if (doubled) {
                        auto* out = decode_buffer(length);
                        field = csv::string_view(out, simd::compact_doubled_quotes(field, out, *parse_flags_));
                    }
                    if (ws_flags_) field = get_trimmed(field, *ws_flags_);
                    sink_->field(sink_->context, slot_, field);
#ifdef CSV_TRACE_CAPTURE
                    CSV_TRACE_CAPTURE(value, doubled ? "decoded" : "slice", row_start + start, column, field.data(), field.size(), length);
#endif
                    ++slot_;
                }

                void end_row(size_t start, size_t end, size_t width) {
                    begin_row();
                    if (sink_->views) {
                        if (decoded_) {
                            if (*sink_->views != decoded_) *sink_->views = decoded_;
                        } else if (*sink_->views != source_) {
                            *sink_->views = source_;
                        }
                    }
                    sink_->row(sink_->context, width, bytes_.substr(start, end - start), source_start_ + start);
#ifdef CSV_TRACE_CAPTURE
                    CSV_TRACE_CAPTURE(stage, start, end, width);
#endif
                    slot_ = 0;
                    started_ = false;
                }

            private:
                // Lazily attach stable decoded bytes to this source slice.
                // Each scan owns its buffer, including speculative repairs.
                // Later fields never move previously published views.
                struct Decoded {
                    Decoded(const std::shared_ptr<void>& input, size_t size) : source(input), quotes(size) {}
                    std::shared_ptr<void> source;
                    memory::RawCSVQuoteArena quotes;
                };

                char* decode_buffer(size_t length) {
                    if (!sink_->views) {
                        unescaped_.resize(length);
                        return unescaped_.data();
                    }
                    if (!decoded_) decoded_ = std::make_shared<Decoded>(source_, bytes_.size());
                    return decoded_->quotes.allocate_contiguous(length);
                }

                CSV_FORCE_INLINE bool selected(size_t column) const noexcept {
                    return slot_ < sink_->columns.size() && sink_->columns[slot_] == column;
                }

                void begin_row() {
                    if (started_) return;
                    sink_->begin(sink_->context);
                    started_ = true;
                }

#if CSV_SIMD_ENABLED && defined(CSV_EXPERIMENTAL_RESUME)
                friend CSV_FORCE_INLINE bool stage_plain_row(BoundOutput& output,
                    size_t start, simd::Mask fields, size_t& width) {
                    const auto& sink = *output.sink_;
                    if (!sink.plain || !output.scalars_) return false;
                    width = sink.plain(sink.context, output.bytes_.data() + start, start, fields);
                    output.started_ = true;
                    return true;
                }

                simd::BlockCursor cursor_{};
                friend simd::BlockCursor* resume_cursor(BoundOutput& output) noexcept {
                    return &output.cursor_;
                }
#endif
                Sink* sink_ = nullptr;
                csv::string_view bytes_;
                size_t source_start_ = 0;
                const ParseFlagMap* parse_flags_ = nullptr;
                const WhitespaceMap* ws_flags_ = nullptr;
                size_t slot_ = 0;
                bool started_ = false;
                bool scalars_ = false;
                std::vector<char> unescaped_;
                std::shared_ptr<void> source_;
                std::shared_ptr<Decoded> decoded_;
            };

            using BoundScanner = CSVScanner<BoundOutput>;

            struct RecordSample {
                size_t bytes = 0;
                size_t rows = 0;
            };

            // Scan logical records without materializing fields or retaining the preview.
            template<class Count>
            RecordSample scan_row_widths(csv::string_view bytes, const ParseFlagMap& flags,
                const WhitespaceMap& whitespace, bool finish, Count count) {
                size_t nonempty = 0;
                auto observe = [&](size_t width) {
                    if (width) ++nonempty;
                    count(width);
                };
                const std::vector<size_t> no_columns;
                BoundRowSink sink{no_columns, nullptr, nullptr, nullptr, &observe, [](void*) {},
                    [](void*, size_t, csv::string_view) {},
                    [](void* counter, size_t width, csv::string_view, size_t) {
                        (*static_cast<decltype(observe)*>(counter))(width);
                    }};
                BoundScanner scanner(flags, whitespace);
                RecordSample sample;
                sample.bytes = scanner.parse_chunk(bytes, {}, sink).complete_prefix_length;
                // The guesser scores an unterminated tail. Only complete rows
                // belong in the sample used to extrapolate vector capacity.
                sample.rows = nonempty;
                if (finish) scanner.end_feed();
                return sample;
            }
        }
    }
}
