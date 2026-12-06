#pragma once
#include "row_deque.hpp"

namespace csv {
    namespace internals {
        /** Consumer cursor over the same batches handed off by the parser worker. */
        template<class T>
        class ReaderQueue : public ThreadSafeDeque<T> {
        public:
            bool has_detached_rows() const noexcept { return index_ < batch_.size(); }
            bool has_rows() const noexcept { return has_detached_rows() || !this->empty(); }

            bool try_copy_front(T& item) const {
                if (!has_detached_rows()) return ThreadSafeDeque<T>::try_copy_front(item);
                item = batch_[index_];
                return true;
            }

            T pop() {
                if (has_detached_rows()) return std::move(batch_[index_++]);
#if CSV_ENABLE_THREADS
                return this->pop_front_with_batch(batch_, index_);
#else
                return this->pop_front();
#endif
            }

        private:
            std::vector<T> batch_;
            size_t index_ = 0;
        };
    }
}
