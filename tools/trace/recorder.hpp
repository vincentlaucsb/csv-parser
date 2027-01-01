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
        std::string detail;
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
        size_t column = 0, scan_column = 0;
        std::string evidence;

        void emit(Site site, const char* kind, size_t start, size_t end,
            size_t col = 0, std::string detail = {}) {
            if (events.size() >= cap) {
                truncated = true;
                return;
            }
            events.push_back({site, kind, start, end, rows + (std::string(kind) == "error" && rows > published ? 0 : 1), col, window, limit, std::move(detail)});
        }

        void advance(size_t offset, size_t count) {
            if (offset != consumed) throw std::logic_error("Noncontiguous driver offsets");
            consumed += count;
        }

        void header(Site site, size_t offset, size_t skip, size_t count) {
            window = offset;
            limit = offset + count;
            advance(offset, count);
            prefix += skip;
            header_bytes += count - skip;
            emit(site, "header", offset, consumed);
        }

        void dense(Site site, size_t offset, size_t count) {
            window = begin_row = offset;
            limit = offset + count;
            advance(offset, count);
            typed += count;
            emit(site, "dense", offset, consumed);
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
            emit(site, pack ? "window" : resume ? "resume" : "startup", consumed, consumed);
        }

        void load(Site site, size_t offset, uint64_t quotes, bool inside) {
            if (!first_block) first_block = window + offset;
            ++blocks;
            base = window + offset;
            evidence = std::to_string(base) + " " + std::to_string(quotes) + " " + std::to_string(inside);
            emit(site, "load", base, base + width, 0, evidence);
        }

        void special(Site site, uint64_t bits) {
            evidence += " " + std::to_string(bits);
            emit(site, "candidates", base, base + width, 0, evidence);
        }

        void parity(Site site, uint64_t bits) {
            evidence += " " + std::to_string(bits);
            emit(site, "parity", base, base + width, 0, evidence);
        }

        void masks(Site site, uint64_t separators, uint64_t doubled, uint64_t lines, uint64_t crlf) {
            if (events.size() < cap)
                emit(site, "masks", base, base + width, 0, std::to_string(separators) + " " +
                    std::to_string(doubled) + " " + std::to_string(lines) + " " + std::to_string(crlf));
        }

        void pause(Site site, size_t end, size_t next, uint64_t remaining) {
            emit(site, "pause", window + end, window + next, 0, std::to_string(remaining));
        }

        void reuse(Site site, size_t offset, size_t next, uint64_t remaining) {
            base = window + offset;
            ++reuses;
            emit(site, "reuse", window + next, base + width, 0, std::to_string(remaining));
        }

        void reject(Site site, size_t start, size_t field, const char* why) {
            rejected_row = rows + 1;
            reason = why;
            column = field;
            decision = site;
            emit(site, "reject", window + start, base + width, field, reason);
        }

        void handoff(Site site, size_t next, size_t field, bool dfa) {
            transfer = site;
            restart = window + next;
            if (dfa || (row_mode && restart < limit)) emit(site, reason ? "fallback" : "tail", restart, restart, field);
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
                emit(site, "packed", window + start, window + end, fields, sample(record, size));
            else truncated = true;
            ++rows;
        }

        void read(Site site, size_t offset, size_t fields) {
            ++published;
            emit(site, "read", offset, offset, fields);
            if (!truncated) events.back().row = published;
        }

        void scan(Site site, size_t pos, size_t field) {
            search = pos + 1;
            scan_column = field;
            if (active) emit(site, "scan", window + pos, window + search, field);
        }

        void skip(Site site, size_t next) {
            if (!active || next <= search) return;
            skipped += next - search;
            emit(site, "skip", window + search, window + next, scan_column);
        }

        void field(Site site, size_t pos, size_t field, size_t length, const std::vector<size_t>& columns) {
            if (!std::binary_search(columns.begin(), columns.end(), field))
                emit(site, "ignore", window + pos, window + pos + length, field);
        }

        void value(Site site, const char* kind, size_t pos, size_t field,
            const char* data, size_t length, size_t input_length = 0) {
            // Decoding can turn two input quotes into one output byte.
            if (events.size() < cap)
                emit(site, kind, window + pos, window + pos + (input_length ? input_length : length), field, sample(data, length));
        }

        void stage(Site site, size_t start, size_t end, size_t fields) {
            emit(site, "stage", window + start, window + end, fields);
        }

        void failure(Site site) {
            emit(site, "error", begin_row, consumed);
            if (!truncated && rows > published) events.back().row = rows;
        }

        void publish(Site site, int id, const char* text, size_t size) {
            ++published;
            if (events.size() >= cap) { truncated = true; return; }
            emit(site, "publish", begin_row, consumed, 0, std::to_string(id) + " " + sample(text, size));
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
                              << '\t' << e.column << '\t' << e.window << '\t' << e.limit << '\t' << e.detail << '\n';
            }
        }
    };
    inline Recorder recorder;
}
