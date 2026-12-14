#pragma once
#include "row_deque.hpp"

#include <algorithm>
#include <memory>

namespace csv {
    namespace internals {
        /** Synchronous parsing writes directly to the consumer's FIFO.
         *  A background producer instead publishes to shared_, from which
         *  the consumer can detach a batch into the very same FIFO.
         */
        template<class T>
        class ReaderQueue {
        public:
            explicit ReaderQueue(bool threaded = true)
#if CSV_ENABLE_THREADS
                : shared_(threaded ? new ThreadSafeDeque<T> : nullptr)
#endif
            { (void)threaded; }

            SingleThreadDeque<T>& local() noexcept { return local_; }
            ThreadSafeDeque<T>* shared() const noexcept {
#if CSV_ENABLE_THREADS
                return shared_.get();
#else
                return nullptr;
#endif
            }

            bool has_rows() const noexcept { return !local_.empty() || (shared() && !shared()->empty()); }
            size_t size() const noexcept { return local_.size() + (shared() ? shared()->size() : 0); }

            bool is_waitable() const noexcept { return shared() && shared()->is_waitable(); }
            void wait() { if (shared()) shared()->wait(); }
            void notify_all() { if (shared()) shared()->notify_all(); }
            void kill_all() { if (shared()) shared()->kill_all(); }

            bool try_copy_front(T& item) const {
                return local_.try_copy_front(item) || (shared() && shared()->try_copy_front(item));
            }

            T pop() {
#if CSV_ENABLE_THREADS
                if (local_.empty()) return shared_->pop_front_with_batch(local_.records_, local_.index_);
#endif
                return local_.pop_front();
            }

            // Called only after ensure_queued_rows succeeds.
            size_t prepare_batch(size_t limit) {
#if CSV_ENABLE_THREADS
                if (local_.empty()) shared_->detach_front_batch(local_.records_, local_.index_, limit);
#endif
                return (std::min)(limit, local_.size());
            }

        private:
            SingleThreadDeque<T> local_;
#if CSV_ENABLE_THREADS
            std::unique_ptr<ThreadSafeDeque<T>> shared_;
#endif
        };
    }
}
