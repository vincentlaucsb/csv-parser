/** @file
 *  @brief Single-threaded row deque implementation
 */

#pragma once

#include <cstddef>
#include <deque>
#include <iterator>
#include <utility>
#include <vector>

namespace csv {
    namespace internals {
        template<class T> class ReaderQueue;

        /** Consumer-owned FIFO. A synchronous reader exhausts one window
         *  before starting the next. Keep its storage for the next window,
         *  and use the same cursor for detached background batches.
         */
        template<typename T>
        class SingleThreadDeque {
        public:
            SingleThreadDeque(size_t = 100) {}
            SingleThreadDeque(const std::deque<T>& source)
                : records_(source.begin(), source.end()) {}

            bool empty() const noexcept { return index_ == records_.size(); }
            size_t size() const noexcept { return records_.size() - index_; }

            void push_back(T&& item) {
                if (empty()) clear();
                records_.push_back(std::move(item));
            }

            void append_rows(std::vector<T>&& rows) {
                if (rows.empty()) return;
                if (empty()) {
                    records_ = std::move(rows);
                    index_ = 0;
                    return;
                }
                records_.insert(records_.end(), std::make_move_iterator(rows.begin()),
                    std::make_move_iterator(rows.end()));
            }

            T pop_front() { return std::move(take_front()); }

            /** Copy the front item without removing it. */
            bool try_copy_front(T& item) const {
                if (empty()) return false;
                item = records_[index_];
                return true;
            }

            /** Move up to @p max_items rows into a caller-owned batch buffer. */
            size_t drain_front(std::vector<T>& out, size_t max_items) {
                const size_t count = size() < max_items ? size() : max_items;
                out.reserve(out.size() + count);
                for (size_t i = 0; i < count; ++i)
                    out.push_back(pop_front());
                return count;
            }

            bool is_waitable() const noexcept { return waitable_; }
            void wait() {}
            void notify_all() { waitable_ = true; }
            void kill_all() { waitable_ = false; }

            // A chunk consumer can move directly from the current slot.
            T& take_front() noexcept { return records_[index_++]; }
            void clear() noexcept { records_.clear(); index_ = 0; }

        private:
            friend class ReaderQueue<T>;
            std::vector<T> records_;
            size_t index_ = 0;
            bool waitable_ = false;
        };
    }
}
