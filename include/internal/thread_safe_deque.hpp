/** @file
 *  @brief Thread-safe deque for producer-consumer patterns
 * 
 *  Generic container used for cross-thread communication in the CSV parser.
 *  Parser thread pushes rows, main thread pops them.
 *
 *  Design notes: see THREADSAFE_DEQUE_DESIGN.md for protocol details,
 *  invariants, and producer/consumer timing diagrams.
 */

#pragma once

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <iterator>
#include <mutex>
#include <utility>
#include <vector>

#include "common.hpp"

namespace csv {
    namespace internals {
        /** A std::deque wrapper which allows multiple read and write threads to concurrently
         *  access it along with providing read threads the ability to wait for the deque
         *  to become populated.
         *
         *  Concurrency strategy: writer-side mutations (push_back/pop_front) are locked;
         *  hot-path flags (empty/is_waitable) are atomic; inspect() is the synchronized
         *  observation path for tests and diagnostics. Keep inspect() as a local
         *  ThreadSafeDeque affordance instead of promoting a generic queue-view type
         *  into the parser queue concept.
         */
        template<typename T>
        class ThreadSafeDeque {
        public:
            ThreadSafeDeque(size_t notify_size = 100) : _notify_size(notify_size) {}

            ThreadSafeDeque(const ThreadSafeDeque& other) {
                std::lock_guard<std::mutex> lock{ other._lock };
                this->batches_ = other.batches_;
                this->front_index_ = other.front_index_;
                this->size_ = other.size_;
                this->_notify_size = other._notify_size;
                this->_is_empty.store(other._is_empty.load(std::memory_order_acquire), std::memory_order_release);
                this->_is_waitable.store(other._is_waitable.load(std::memory_order_acquire), std::memory_order_release);
            }

            ThreadSafeDeque(const std::deque<T>& source) : ThreadSafeDeque() {
                std::vector<T> rows;
                rows.reserve(source.size());
                for (const auto& row : source) {
                    rows.push_back(row);
                }
                if (!rows.empty()) {
                    this->batches_.push_back(std::move(rows));
                    this->size_ = source.size();
                }
                this->_is_empty.store(source.empty(), std::memory_order_release);
            }

            bool empty() const noexcept {
                return this->_is_empty.load(std::memory_order_acquire);
            }

            void push_back(T&& item) {
                // Keep singleton construction under the lock. Moving it out
                // slowed the producer handing off one row at a time.
                std::lock_guard<std::mutex> lock{ this->_lock };
                std::vector<T> batch;
                batch.push_back(std::move(item));
                this->append_rows_locked(std::move(batch));
            }

            void append_rows(std::vector<T>&& rows) {
                if (rows.empty()) {
                    return;
                }

                std::lock_guard<std::mutex> lock{ this->_lock };
                this->append_rows_locked(std::move(rows));
            }

            T pop_front() noexcept {
                std::lock_guard<std::mutex> lock{ this->_lock };
                return this->pop_front_locked();
            }

            /** Pop the next item and transfer any remaining items in its batch.
             *
             *  When transferring a batch, index points to its first unread item.
             *  A singleton pop leaves both output arguments untouched.
             */
            T pop_front_with_batch(std::vector<T>& batch, size_t& index) noexcept {
                std::lock_guard<std::mutex> lock{ this->_lock };
                if (this->batches_.front().size() - this->front_index_ == 1) {
                    return this->pop_front_locked();
                }
                this->take_front_batch_locked(batch, index);
                return std::move(batch[index++]);
            }

            /** Detach the next vector batch or gather leading singletons up to the limit.
             *  The queue must be nonempty and the limit positive.
             *  Returns true when a whole vector batch was transferred directly.
             */
            bool detach_front_batch(std::vector<T>& batch, size_t& index, size_t limit) {
                std::lock_guard<std::mutex> lock{ this->_lock };
                if (this->batches_.front().size() - this->front_index_ > 1) {
                    this->take_front_batch_locked(batch, index);
                    return true;
                }
                batch.clear();
                index = 0;
                this->drain_front_locked(batch, this->leading_singletons_locked(limit));
                return false;
            }

            /** Copy the front item without removing it.
             *
             *  Returns false when the queue is empty. The copy and emptiness
             *  check share one critical section so the consumer observes a
             *  coherent front item while the producer appends rows.
             */
            bool try_copy_front(T& item) const {
                std::lock_guard<std::mutex> lock{ this->_lock };
                if (this->size_ == 0) {
                    return false;
                }

                item = this->batches_.front()[this->front_index_];
                return true;
            }

            /** Append up to @p max_items rows to a caller-owned buffer under one lock.
             *
             *  Move each contiguous range in order, leaving any unread suffix
             *  at the front of the queue for the next consumer operation.
             */
            size_t drain_front(std::vector<T>& out, size_t max_items) {
                std::lock_guard<std::mutex> lock{ this->_lock };
                return this->drain_front_locked(out, max_items);
            }

            /** Invoke @p callback with a synchronized copy of queued rows.
             *
             *  Intended for tests and diagnostics that need stable indexed
             *  observation without exposing unsynchronized random access. The
             *  plain vector snapshot is deliberate: callers do not need to know
             *  whether the underlying queue is batch-backed, and RowDequeLike
             *  should not grow a custom inspection-view abstraction.
             */
            template<typename Callback>
            void inspect(Callback&& callback) const {
                std::vector<T> snapshot;
                {
                    std::lock_guard<std::mutex> lock{ this->_lock };
                    snapshot.reserve(this->size_);

                    bool first_batch = true;
                    for (const auto& batch : this->batches_) {
                        const size_t start = first_batch ? this->front_index_ : 0;
                        first_batch = false;

                        for (size_t i = start; i < batch.size(); ++i) {
                            snapshot.push_back(batch[i]);
                        }
                    }
                }

                std::forward<Callback>(callback)(snapshot);
            }

            /** Returns true if a thread is actively pushing items to this deque */
            bool is_waitable() const noexcept {
                return this->_is_waitable.load(std::memory_order_acquire);
            }

            void wait() {
                if (!is_waitable()) {
                    return;
                }

                std::unique_lock<std::mutex> lock{ this->_lock };
                this->_cond.wait(lock, [this] { return this->size_ >= _notify_size || !this->is_waitable(); });
                lock.unlock();
            }

            size_t size() const noexcept {
                std::lock_guard<std::mutex> lock{ this->_lock };
                return this->size_;
            }

            /** Tell listeners that this deque is actively being pushed to */
            void notify_all() {
                std::lock_guard<std::mutex> lock{ this->_lock };
                this->_is_waitable.store(true, std::memory_order_release);
                this->_cond.notify_all();
            }

            void kill_all() {
                std::lock_guard<std::mutex> lock{ this->_lock };
                this->_is_waitable.store(false, std::memory_order_release);
                this->_cond.notify_all();
            }

        private:
            std::atomic<bool> _is_empty{ true };      // Lock-free empty() check
            std::atomic<bool> _is_waitable{ false };  // Lock-free is_waitable() check
            size_t _notify_size;
            mutable std::mutex _lock;
            std::condition_variable _cond;
            std::deque<std::vector<T>> batches_;
            size_t front_index_ = 0;
            size_t size_ = 0;

            CSV_FORCE_INLINE void append_rows_locked(std::vector<T>&& rows) {
                const size_t count = rows.size();
                this->batches_.push_back(std::move(rows));
                this->size_ += count;
                this->_is_empty.store(false, std::memory_order_release);

                if (this->size_ >= _notify_size) {
                    this->_cond.notify_all();
                }
            }

            size_t drain_front_locked(std::vector<T>& out, size_t max_items) {
                using Difference = typename std::vector<T>::difference_type;
                const size_t count = (std::min)(this->size_, max_items);
                out.reserve(out.size() + count);

                size_t remaining = count;
                while (remaining > 0) {
                    auto& batch = this->batches_.front();
                    const size_t take = (std::min)(batch.size() - this->front_index_, remaining);
                    auto first = batch.begin() + static_cast<Difference>(this->front_index_);
                    auto last = first + static_cast<Difference>(take);
                    out.insert(out.end(), std::make_move_iterator(first), std::make_move_iterator(last));

                    this->front_index_ += take;
                    this->size_ -= take;
                    remaining -= take;
                    this->discard_exhausted_front_batch();
                }

                this->mark_empty_if_drained();
                return count;
            }

            size_t leading_singletons_locked(size_t limit) const noexcept {
                const size_t available = std::min(this->size_, limit);
                // The serial parser produces only singleton batches.
                if (this->size_ == this->batches_.size()) return available;
                size_t count = 1;
                for (auto next = std::next(this->batches_.begin());
                     count < available && next != this->batches_.end() && next->size() == 1; ++next) {
                    ++count;
                }
                return count;
            }

            void take_front_batch_locked(std::vector<T>& batch, size_t& index) noexcept {
                batch = std::move(this->batches_.front());
                index = this->front_index_;
                this->size_ -= batch.size() - this->front_index_;
                this->batches_.pop_front();
                this->front_index_ = 0;
                this->mark_empty_if_drained();
            }

            T pop_front_locked() noexcept {
                T item = std::move(this->batches_.front()[this->front_index_]);
                this->front_index_++;
                this->size_--;
                this->discard_exhausted_front_batch();
                this->mark_empty_if_drained();
                return item;
            }

            void mark_empty_if_drained() noexcept {
                if (this->size_ == 0) {
                    this->_is_empty.store(true, std::memory_order_release);
                }
            }

            void discard_exhausted_front_batch() noexcept {
                while (!this->batches_.empty() && this->front_index_ >= this->batches_.front().size()) {
                    this->batches_.pop_front();
                    this->front_index_ = 0;
                }
            }
        };
    }
}
