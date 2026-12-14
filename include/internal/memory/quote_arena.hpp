/** @file
 *  @brief Stable sidecar storage for parser-realized quoted field bytes
 */

#pragma once

#include <algorithm>
#include <cassert>
#include <memory>
#include <new>

#include "../common.hpp"
#include "block_arena.hpp"

namespace csv {
    namespace internals {
        namespace memory {
            class RawCSVQuoteArena {
            public:
                explicit RawCSVQuoteArena(size_t block_capacity = internals::PAGE_SIZE) : arena_(block_capacity) {}

                CSVChunkIndex append(csv::string_view bytes) {
                    auto allocation = this->allocate_contiguous(bytes.size());
                    if (!bytes.empty()) std::copy(bytes.begin(), bytes.end(), allocation.data);
                    return allocation.offset;
                }

                RawCSVBlockArena<char>::Allocation allocate_contiguous(size_t length) {
                    // The parser appends disjoint fields from one slice. Only the
                    // producer advances used_. Published views never read it.
                    if (capacity_ == 0) return arena_.allocate_contiguous(length);
                    if (length == 0) return { checked_offset(used_ + arena_.size()), nullptr };
                    if (length <= capacity_ - used_) {
                        if (!flat_) {
                            flat_.reset(new (std::nothrow) char[capacity_]);
                            if (!flat_) {
                                // No view has been published yet. Try smaller blocks.
                                reserve_directory(capacity_);
                                capacity_ = 0;
                                return arena_.allocate_contiguous(length);
                            }
                        }
                        const auto start = used_;
                        used_ += length;
                        return { checked_offset(start), flat_.get() + start };
                    }

                    // A size hint is not a hard limit. Keep earlier addresses
                    // stable if a caller appends more than the estimated bytes.
                    used_ = capacity_;
                    auto extra = arena_.allocate_contiguous(length);
                    extra.offset = checked_offset(capacity_ + extra.offset);
                    return extra;
                }

                csv::string_view view(size_t start, size_t length) const {
                    if (!length) return {};
                    if (start < capacity_) {
                        assert(length <= capacity_ - start);
                        return csv::string_view(flat_.get() + start, length);
                    }
                    return arena_.view(start - capacity_, length);
                }

                // Called before parsing, once the size of this slice is known.
                // A single escape in a very large custom window should not
                // require a contiguous allocation the size of that window.
                void reserve_for_source_size(size_t source_size) {
                    if (used_ || arena_.size()) return;
                    if (source_size <= CSV_CHUNK_SIZE_DEFAULT) {
                        capacity_ = source_size;
                    } else {
                        capacity_ = 0;
                        reserve_directory(source_size);
                    }
                }

            private:
                RawCSVBlockArena<char> arena_;
                std::unique_ptr<char[]> flat_;
                size_t capacity_ = 0;
                size_t used_ = 0;

                void reserve_directory(size_t bytes) {
                    arena_.reserve_blocks(bytes / internals::PAGE_SIZE + (bytes % internals::PAGE_SIZE != 0) + 1);
                }

                CSVChunkIndex checked_offset(size_t value) const noexcept {
                    assert(value <= CSV_CHUNK_INDEX_MAX);
                    return static_cast<CSVChunkIndex>(value);
                }
            };
        }
    }
}
