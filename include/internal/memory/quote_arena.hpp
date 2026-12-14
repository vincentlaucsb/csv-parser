/** @file
 *  @brief Contiguous storage for decoded fields and synthesized rows.
 */

#pragma once

#include <algorithm>
#include <cassert>
#include <memory>
#include <new>
#include <utility>

#include "../common.hpp"

namespace csv {
    namespace internals {
        namespace memory {
            class RawCSVQuoteArena {
            public:
                struct Allocation {
                    size_t offset;
                    char* data;
                };

                explicit RawCSVQuoteArena(size_t capacity = 0) : capacity_(capacity) {}

                size_t size() const noexcept { return used_; }

                // A scanner consumes disjoint fields from one immutable slice.
                // Even before compaction their lengths sum to at most its size.
                // Allocate once on the first escape, before publishing its row.
                CSV_FORCE_INLINE Allocation allocate_contiguous(size_t length) {
                    assert(used_ <= capacity_ && length <= capacity_ - used_);
                    if (used_ + length > committed_) commit(used_ + length);
                    const auto start = used_;
                    used_ += length;
                    return { start, bytes_.get() + start };
                }

                // Only the producer accesses used_. Published rows read the
                // immutable base pointer and their own completed byte ranges.
                CSV_FORCE_INLINE csv::string_view view(size_t start, size_t length) const noexcept {
                    return length ? csv::string_view(bytes_.get() + start, length) : csv::string_view();
                }

                // Synthesized DataFrame rows hold offsets only until the builder
                // returns. Never grow storage that a scanner or reader can see.
                size_t append_unpublished(csv::string_view value) {
                    const size_t start = used_;
                    if (value.empty()) return start;
                    if (value.size() > capacity_ - start) {
                        RawCSVQuoteArena larger((std::max)(start + value.size(), capacity_ * 2));
                        if (start) std::copy_n(bytes_.get(), start, larger.allocate_contiguous(start).data);
                        *this = std::move(larger);
                    }
                    std::copy(value.begin(), value.end(), allocate_contiguous(value.size()).data);
                    return start;
                }

            private:
                void commit(size_t required) {
#if defined(_WIN32) && CSV_EXCEPTIONS_ENABLED
                    // A retained row may pin a very large slice for a single
                    // escape. Reserve its address range once, then commit only
                    // the prefix we use. Keep small allocations on the heap.
                    const size_t step = 256 * 1024;
                    if (capacity_ > step) {
                        if (!bytes_) {
                            auto base = VirtualAlloc(nullptr, capacity_, MEM_RESERVE, PAGE_READWRITE);
                            if (!base) throw std::bad_alloc();
                            bytes_.get_deleter().reserved = true;
                            bytes_.reset(static_cast<char*>(base));
                        }
                        const size_t extra = step - 1 - ((required - 1) % step);
                        const size_t end = required + (std::min)(extra, capacity_ - required);
                        if (!VirtualAlloc(bytes_.get() + committed_, end - committed_, MEM_COMMIT, PAGE_READWRITE))
                            throw std::bad_alloc();
                        committed_ = end;
                        return;
                    }
#else
                    (void)required;
#endif
                    bytes_.reset(new char[capacity_]);
                    committed_ = capacity_;
                }

#if defined(_WIN32) && CSV_EXCEPTIONS_ENABLED
                struct Release {
                    // libstdc++ checks default construction before the enclosing class is complete.
                    Release() noexcept : reserved(false) {}
                    bool reserved;
                    void operator()(char* p) const noexcept {
                        if (reserved) VirtualFree(p, 0, MEM_RELEASE);
                        else delete[] p;
                    }
                };
                std::unique_ptr<char[], Release> bytes_;
#else
                std::unique_ptr<char[]> bytes_;
#endif
                size_t committed_ = 0;
                size_t used_ = 0;
                size_t capacity_;
            };
        }
    }
}
