#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <utility>

#include "col_names.hpp"
#include "common.hpp"
#include "csv_exceptions.hpp"
#include "memory/field_scalar_list.hpp"

namespace csv {
    namespace internals {
        class JsonConverter;
        using memory::CSVFieldScalarList;

        inline bool packed_row_too_large(CSVError& error) {
            return fail_static(error, CSVErrorCode::RowTooLarge, "CSV record exceeds packed storage capacity.");
        }

        // One stable output block. CSVRow pins this block, never the source.
        struct RawCSVData {
            RawCSVData(size_t n, size_t source, const ConstColNamesPtr& names, bool eager)
                : bytes(new char[n]), source_start(source), col_names(names),
                  field_scalars(PAGE_SIZE / sizeof(CSVFieldScalar), eager ? n / 4 : 0) {}
            std::unique_ptr<char[]> bytes;
            size_t source_start;
            ConstColNamesPtr col_names;
            mutable lazy_shared_ptr<JsonConverter> json_converter;
            CSVFieldScalarList field_scalars;
            bool has_field_scalars() const noexcept { return !field_scalars.empty(); }
        };
        using RawCSVDataPtr = std::shared_ptr<RawCSVData>;

        // Native-endian, in-process only. Payloads are byte strings, possibly
        // containing NULs. memcpy avoids alignment and object-lifetime assumptions.
        struct Packed {
            static CSV_FORCE_INLINE std::uint32_t load(const char* at) noexcept {
                std::uint32_t v;
                std::memcpy(&v, at, sizeof(v));
                return v;
            }
            static CSV_FORCE_INLINE void store(char* at, std::uint32_t v) noexcept {
                std::memcpy(at, &v, sizeof(v));
            }
            static CSV_FORCE_INLINE size_t header(size_t width) noexcept {
                return 4 * (width + 2);
            }
            static CSV_FORCE_INLINE csv::string_view field(const char* record, size_t width, size_t i) noexcept {
                const char* entry = record + 4 * (i + 1);
                const auto first = load(entry);
                return csv::string_view(record + header(width) + first, load(entry + 4) - first);
            }
        };

        // A monotonic arena per producer. Only the in-flight record may move.
        // Records are [u32 width][u32 offsets[width+1]][decoded payload].
        class PackedWriter {
            // Cap a block so pointer differences and all offsets (including the
            // eager scalar index) are representable even on 32-bit targets.
            static CSV_FORCE_INLINE size_t limit() noexcept {
                return (std::min)(size_t(CSV_CHUNK_INDEX_MAX),
                    static_cast<size_t>((std::numeric_limits<std::ptrdiff_t>::max)()));
            }
        public:
            void reset(const ConstColNamesPtr& names, size_t source, bool eager, size_t hint) {
                release();
                names_ = names;
                source_ = source;
                eager_ = eager;
                expected_ = names && !names->empty() ? names->size() : 8;
                normal_ = (std::min)(size_t(256 * 1024), (std::max)(size_t(4096), hint));
            }
            void release() noexcept {
                block_.reset();
                record_ = end_ = payload_ = next_ = nullptr;
            }
            void expect(size_t width) noexcept { expected_ = width; }
            const RawCSVDataPtr& owner() const noexcept { return block_; }
            /** Writable bytes from a pointer returned by prepare() to the block end. */
            CSV_FORCE_INLINE size_t room(const char* at) const noexcept {
                return static_cast<size_t>(end_ - at);
            }
            CSV_FORCE_INLINE char* prepare(size_t i, size_t length) {
                if (i == 0) return start(length);
                if (i >= reserved_ || static_cast<size_t>(end_ - next_) < length)
                    return extend(i, length);
                return next_;
            }
            CSV_FORCE_INLINE void commit(size_t i, size_t length) {
                next_ += length;
                const size_t used = static_cast<size_t>(next_ - payload_);
                Packed::store(record_ + 4 * (i + 2), static_cast<std::uint32_t>(used));
            }
            CSV_FORCE_INLINE char* finish(size_t width) {
                if (!width) start(0);
                if (!record_) return nullptr;
                if (width != reserved_) {
                    char* exact = record_ + Packed::header(width);
                    const size_t n = static_cast<size_t>(next_ - payload_);
                    if (n) std::memmove(exact, payload_, n);
                    next_ = exact + n;
                    if (width) expected_ = width;
                }
                Packed::store(record_, static_cast<std::uint32_t>(width));
                Packed::store(record_ + 4, 0);
                const auto result = record_;
                record_ = next_;
                return result;
            }
        private:
            // Keep scanning to the true record boundary. A null record is
            // reported in source order, after speculative repairs and discards.
            char* overflow() noexcept {
                release();
                reserved_ = 0;
                return nullptr;
            }
            CSV_FORCE_INLINE size_t prefix() const { return eager_ ? 4 : 0; }
            void allocate(size_t needed) {
                const size_t n = (std::max)(normal_, needed);
                block_ = std::make_shared<RawCSVData>(n, source_, names_, eager_);
                record_ = block_->bytes.get();
                end_ = record_ + n;
            }
            CSV_FORCE_INLINE char* start(size_t length) {
                reserved_ = expected_;
                if (reserved_ > max_width()) return overflow();
                const size_t header = prefix() + Packed::header(reserved_);
                if (length > limit() - header) return overflow();
                if (!record_ || static_cast<size_t>(end_ - record_) < header + length)
                    allocate(header + length);
                record_ += prefix();
                payload_ = next_ = record_ + Packed::header(reserved_);
                return next_;
            }

            size_t max_width() const noexcept { return (limit() - prefix()) / 4 - 2; }

            // Only the unfinished record can move. Preserve completed offsets
            // separately from the payload when growing the reserved header.
            char* extend(size_t i, size_t length) {
                if (!record_ || i >= max_width()) return overflow();
                const size_t width = i >= reserved_ ? (std::min)(max_width(), reserved_ * 2) : reserved_;
                const size_t used = static_cast<size_t>(next_ - payload_);
                const size_t available = limit() - prefix() - Packed::header(width);
                if (used > available || length > available - used) return overflow();
                const size_t needed = Packed::header(width) + used + length;
                if (needed > static_cast<size_t>(end_ - record_)) {
                    auto previous = std::move(block_);
                    auto from = record_;
                    const size_t growth = used + (std::min)(used, limit() - prefix() - used);
                    allocate(prefix() + (std::max)(needed, growth));
                    record_ += prefix();
                    if (i) std::memcpy(record_ + 8, from + 8, i * 4);
                    if (used) std::memcpy(record_ + Packed::header(width), payload_, used);
                } else if (used) {
                    std::memmove(record_ + Packed::header(width), payload_, used);
                }
                reserved_ = width;
                payload_ = record_ + Packed::header(width);
                next_ = payload_ + used;
                return next_;
            }
            RawCSVDataPtr block_;
            ConstColNamesPtr names_;
            size_t source_ = 0, normal_ = 0, expected_ = 0, reserved_ = 0;
            bool eager_ = false;
            char *record_ = nullptr, *end_ = nullptr, *payload_ = nullptr, *next_ = nullptr;
        };
    }
}
