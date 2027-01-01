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
#include "data_type.hpp"

namespace csv {
    namespace internals {
        class JsonConverter;

        inline bool packed_row_too_large(CSVError& error) {
            return fail_static(error, CSVErrorCode::RowTooLarge, "CSV record exceeds packed storage capacity.");
        }

        // One stable output block. CSVRow pins this block, never the source.
        struct RawCSVData {
            RawCSVData(size_t n, size_t source, const ConstColNamesPtr& names)
                : bytes(new char[n]), source_start(source), col_names(names) {}
            std::unique_ptr<char[]> bytes;
            size_t source_start;
            ConstColNamesPtr col_names;
            mutable lazy_shared_ptr<JsonConverter> json_converter;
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
            static CSV_FORCE_INLINE CSVFieldScalar scalar(const char* record, size_t i) noexcept {
                static_assert(std::is_trivially_copyable<CSVFieldScalar>::value,
                    "Packed scalars must support byte copies");
                CSVFieldScalar value;
                const auto offset = load(record);
                if (offset) std::memcpy(&value, record + offset + i * sizeof(value), sizeof(value));
                return value;
            }
        };

        // A monotonic arena per producer. Only the in-flight record may move.
        // Each record holds a u32 scalar offset (zero for lazy rows), width + 1
        // u32 field offsets, decoded text and optional unaligned scalar values.
        // CSVRow carries the width. All offsets are local to this record.
        template<bool EagerClassify, CSVChunkIndex MaxOffset = CSV_CHUNK_INDEX_MAX,
            std::ptrdiff_t MaxSpan = (std::numeric_limits<std::ptrdiff_t>::max)()>
        class PackedWriter {
#ifdef CSV_TRACE_CAPTURE
            friend struct ::csv_trace::Recorder;
#endif
            static_assert(MaxOffset >= 8 && MaxSpan >= 8, "Packed limits must fit an empty record header");

            // The header and text must fit a 32-bit offset. Pointer differences
            // within the entire block, including scalars, must fit MaxSpan.
            static CSV_FORCE_INLINE size_t limit() noexcept {
                return (std::min)(size_t(MaxOffset), static_cast<size_t>(MaxSpan));
            }
        public:
            void reset(const ConstColNamesPtr& names, size_t source, size_t hint) {
                release();
                names_ = names;
                source_ = source;
                expected_ = names && !names->empty() ? names->size() : 8;
                const size_t cap = (std::min)(size_t(256 * 1024), limit());
                normal_ = (std::min)(cap, (std::max)(size_t(4096), hint));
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
                Packed::store(record_ + 4, 0);
                IF_CONSTEXPR (EagerClassify) {
                    if (!append_scalars(width)) return overflow();
                } else {
                    Packed::store(record_, 0);
                }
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
            // Classify the final logical text once, after compaction. Earlier
            // records can already be visible to a consumer of the same block.
            bool append_scalars(size_t width) {
                const size_t offset = static_cast<size_t>(next_ - record_);
                const auto max_span = static_cast<size_t>(MaxSpan);
                if (width > (max_span - offset) / sizeof(CSVFieldScalar)) return false;
                const size_t bytes = width * sizeof(CSVFieldScalar);
                Packed::store(record_, static_cast<std::uint32_t>(offset));
                if (room(next_) < bytes) {
                    auto previous = std::move(block_);
                    const auto* from = record_;
                    allocate(offset + bytes);
                    std::memcpy(record_, from, offset);
                    next_ = record_ + offset;
                }
                for (size_t i = 0; i < width; ++i) {
                    const auto value = classify_field_scalar(Packed::field(record_, width, i));
                    std::memcpy(next_, &value, sizeof(value));
                    next_ += sizeof(value);
                }
                return true;
            }
            void allocate(size_t needed) {
                const size_t n = (std::max)(normal_, needed);
                block_ = std::make_shared<RawCSVData>(n, source_, names_);
                record_ = block_->bytes.get();
                end_ = record_ + n;
            }
            // A large field can fill a fresh block by itself. Make room for
            // known scalars so finishing the row needn't copy all its text.
            // Keep text allocations within limit() even when the final
            // record, including its scalars, can be larger.
            static size_t with_scalar_space(size_t needed, size_t fields) noexcept {
                IF_CONSTEXPR (EagerClassify) {
                    if (fields <= (limit() - needed) / sizeof(CSVFieldScalar))
                        return needed + fields * sizeof(CSVFieldScalar);
                }
                return needed;
            }
            CSV_FORCE_INLINE char* start(size_t length) {
                reserved_ = expected_;
                if (reserved_ > max_width()) return overflow();
                const size_t header = Packed::header(reserved_);
                if (length > limit() - header) return overflow();
                if (!record_ || static_cast<size_t>(end_ - record_) < header + length)
                    allocate(with_scalar_space(header + length, 1));
                payload_ = next_ = record_ + header;
                return next_;
            }

            static size_t max_width() noexcept { return limit() / 4 - 2; }

            // Only the unfinished record can move. Preserve completed offsets
            // separately from the payload when growing the reserved header.
            char* extend(size_t i, size_t length) {
                if (!record_ || i >= max_width()) return overflow();
                const size_t width = i >= reserved_ ? (std::min)(max_width(), reserved_ * 2) : reserved_;
                const size_t used = static_cast<size_t>(next_ - payload_);
                const size_t available = limit() - Packed::header(width);
                if (used > available || length > available - used) return overflow();
                const size_t needed = Packed::header(width) + used + length;
                if (needed > static_cast<size_t>(end_ - record_)) {
                    auto previous = std::move(block_);
                    auto from = record_;
                    const size_t growth = used + (std::min)(used, limit() - used);
                    allocate((std::max)(with_scalar_space(needed, i + 1), growth));
                    // prepare() routes the first field through start(), so
                    // even an empty payload has at least one field offset.
                    std::memcpy(record_ + 8, from + 8, i * 4);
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
            char *record_ = nullptr, *end_ = nullptr, *payload_ = nullptr, *next_ = nullptr;
        };
    }
}
