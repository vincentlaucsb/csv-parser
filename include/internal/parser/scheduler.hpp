/** @file
 *  @brief Runtime read scheduling for CSVReader.
 */

#pragma once

#include <exception>
#include <functional>
#include <utility>

#include "../common.hpp"

#ifdef CSV_HAS_CXX20
#include <concepts>
#endif

#if CSV_ENABLE_THREADS
#include <condition_variable>
#include <mutex>
#include <thread>
#endif

namespace csv {
    namespace internals {
        /** Synchronous read scheduler used by no-thread builds and runtime opt-out.
         *
         *  It mirrors the threaded scheduler's tiny surface so CSVReader can keep
         *  worker-launch and exception-transfer details out of its public facade
         *  logic.
         */
        class SynchronousCSVReadScheduler {
        public:
            SynchronousCSVReadScheduler() noexcept = default;

            explicit SynchronousCSVReadScheduler(bool enabled) noexcept {
                (void)enabled;
            }

            void set_threading_enabled(bool enabled) noexcept {
                (void)enabled;
            }

            void run(std::function<void()> task) {
                task();
            }

            void run(
                std::function<void()> task,
                const std::function<void()>& before_async_run
            ) {
                (void)before_async_run;
                this->run(std::move(task));
            }

            void join() noexcept {}
            void shutdown() noexcept {}

            bool wait_if_active(
                const std::function<bool()>& is_waitable,
                const std::function<void()>& wait
            ) {
                (void)is_waitable;
                (void)wait;
                return false;
            }

            void clear_exception() noexcept {}

            std::exception_ptr take_exception() noexcept {
                return nullptr;
            }

            void adopt_exception(std::exception_ptr eptr) noexcept {
                (void)eptr;
            }

            void rethrow_exception_if_any() {}
        };

#if CSV_ENABLE_THREADS
        /** Thread-backed scheduler selected when CSV_ENABLE_THREADS is available.
         *
         *  Starts one coordinator on the first asynchronous request and reuses
         *  it for subsequent source windows. The reader serializes scheduling
         *  operations. The coordinator shares task completion and exception
         *  state with the reader through one mutex.
         */
        class ThreadedCSVReadScheduler {
        public:
            ThreadedCSVReadScheduler() noexcept = default;

            ThreadedCSVReadScheduler(const ThreadedCSVReadScheduler&) = delete;
            ThreadedCSVReadScheduler& operator=(const ThreadedCSVReadScheduler&) = delete;

            ~ThreadedCSVReadScheduler() {
                this->shutdown();
            }

            void run(
                std::function<void()> task,
                const std::function<void()>& before_async_run = std::function<void()>()
            ) {
                this->join();
                this->clear_exception();

                // Start the coordinator before the callback can mark a queue
                // waitable. A failed thread launch leaves no work outstanding.
                if (!this->worker_.joinable()) {
                    this->worker_ = std::thread([this] { this->coordinate(); });
                }
                if (before_async_run) {
                    before_async_run();
                }

                {
                    std::lock_guard<std::mutex> lock(this->mutex_);
                    this->task_.swap(task);
                    this->active_ = true;
                }
                this->condition_.notify_one();
            }

            void join() noexcept {
                if (this->worker_.joinable()) {
                    std::unique_lock<std::mutex> lock(this->mutex_);
                    this->condition_.wait(lock, [this] { return !this->active_; });
                }
            }

            void shutdown() noexcept {
                this->join();
                if (!this->worker_.joinable()) {
                    return;
                }
                {
                    std::lock_guard<std::mutex> lock(this->mutex_);
                    this->stopping_ = true;
                }
                this->condition_.notify_one();
                this->worker_.join();
                this->stopping_ = false;
            }

            bool wait_if_active(
                const std::function<bool()>& is_waitable,
                const std::function<void()>& wait
            ) {
                if (is_waitable()) {
                    wait();
                    return true;
                }

                return false;
            }

            void clear_exception() noexcept {
                std::lock_guard<std::mutex> lock(this->mutex_);
                this->exception_ = nullptr;
            }

            bool has_exception() noexcept {
                std::lock_guard<std::mutex> lock(this->mutex_);
                return static_cast<bool>(this->exception_);
            }

            std::exception_ptr take_exception() noexcept {
                std::lock_guard<std::mutex> lock(this->mutex_);
                auto eptr = this->exception_;
                this->exception_ = nullptr;
                return eptr;
            }

            void adopt_exception(std::exception_ptr eptr) noexcept {
                std::lock_guard<std::mutex> lock(this->mutex_);
                this->exception_ = std::move(eptr);
            }

            void rethrow_exception_if_any() {
#if CSV_EXCEPTIONS_ENABLED
                if (auto eptr = this->take_exception()) {
                    std::rethrow_exception(eptr);
                }
#endif
            }

        private:
            std::thread worker_;
            std::mutex mutex_;
            std::condition_variable condition_;
            std::function<void()> task_;
            std::exception_ptr exception_ = nullptr;
            bool active_ = false;
            bool stopping_ = false;

            void coordinate() noexcept {
                std::unique_lock<std::mutex> lock(this->mutex_);
                for (;;) {
                    this->condition_.wait(lock, [this] {
                        return this->active_ || this->stopping_;
                    });
                    if (this->stopping_) {
                        return;
                    }
                    {
                        std::function<void()> task;
                        task.swap(this->task_);
                        lock.unlock();
                        this->run_now(task);
                        // Release captures before making completion observable.
                    }
                    lock.lock();
                    this->active_ = false;
                    this->condition_.notify_one();
                }
            }

            void run_now(const std::function<void()>& task) noexcept {
                CSV_TRY {
                    task();
                }
                CSV_CATCH((...), {
                    this->adopt_exception(std::current_exception());
                })
            }
        };

        /** Runtime scheduler selector used by CSVReader.
         *
         *  Keeps runtime threading policy at the boundary without virtual
         *  dispatch. The selected concrete scheduler is stored as a void* and
         *  identified by comparing it to the owned threaded scheduler.
         */
        class CSVReadScheduler {
        public:
            explicit CSVReadScheduler(bool threading_enabled = true) noexcept {
                this->select(threading_enabled);
            }

            CSVReadScheduler(const CSVReadScheduler&) = delete;
            CSVReadScheduler& operator=(const CSVReadScheduler&) = delete;

            ~CSVReadScheduler() = default;

            void set_threading_enabled(bool enabled) noexcept {
                if (enabled) {
                    this->join();
                }
                else {
                    this->shutdown();
                }
                auto eptr = this->take_exception();
                this->select(enabled);
                this->adopt_exception(std::move(eptr));
            }

            void run(
                std::function<void()> task,
                const std::function<void()>& before_async_run = std::function<void()>()
            ) {
                if (this->is_threaded()) {
                    this->threaded_.run(std::move(task), before_async_run);
                }
                else {
                    this->sync_.run(std::move(task));
                }
            }

            bool wait_if_active(
                const std::function<bool()>& is_waitable,
                const std::function<void()>& wait
            ) {
                return this->is_threaded()
                    && this->threaded_.wait_if_active(is_waitable, wait);
            }

            void join() noexcept {
                if (this->is_threaded()) {
                    this->threaded_.join();
                }
            }

            void shutdown() noexcept {
                this->threaded_.shutdown();
            }

            void clear_exception() noexcept {
                if (this->is_threaded()) {
                    this->threaded_.clear_exception();
                }
                else {
                    this->sync_.clear_exception();
                }
            }

            bool has_exception() noexcept {
                return this->is_threaded() && this->threaded_.has_exception();
            }

            std::exception_ptr take_exception() noexcept {
                return this->is_threaded()
                    ? this->threaded_.take_exception()
                    : this->sync_.take_exception();
            }

            void adopt_exception(std::exception_ptr eptr) noexcept {
                if (this->is_threaded()) {
                    this->threaded_.adopt_exception(std::move(eptr));
                }
                else {
                    this->sync_.adopt_exception(std::move(eptr));
                }
            }

            void rethrow_exception_if_any() {
#if CSV_EXCEPTIONS_ENABLED
                if (auto eptr = this->take_exception()) {
                    std::rethrow_exception(eptr);
                }
#endif
            }

        private:
            SynchronousCSVReadScheduler sync_;
            ThreadedCSVReadScheduler threaded_;
            void* scheduler_ = &sync_;

            void select(bool threading_enabled) noexcept {
                if (threading_enabled) {
                    this->scheduler_ = &this->threaded_;
                }
                else {
                    this->scheduler_ = &this->sync_;
                }
            }

            bool is_threaded() const noexcept {
                return this->scheduler_ == &this->threaded_;
            }
        };
#else
        using CSVReadScheduler = SynchronousCSVReadScheduler;
#endif

#ifdef CSV_HAS_CXX20
        template<typename Scheduler>
        concept CSVConcreteReadSchedulerLike = requires(
            Scheduler scheduler,
            std::function<void()> task,
            std::function<void()> before_async_run,
            std::function<bool()> is_waitable,
            std::exception_ptr eptr
        ) {
            { scheduler.run(task) } -> std::same_as<void>;
            { scheduler.run(task, before_async_run) } -> std::same_as<void>;
            { scheduler.wait_if_active(is_waitable, before_async_run) } -> std::same_as<bool>;
            { scheduler.join() } -> std::same_as<void>;
            { scheduler.clear_exception() } -> std::same_as<void>;
            { scheduler.take_exception() } -> std::same_as<std::exception_ptr>;
            { scheduler.adopt_exception(eptr) } -> std::same_as<void>;
            { scheduler.rethrow_exception_if_any() } -> std::same_as<void>;
        };

        template<typename Scheduler>
        concept CSVReadSchedulerLike = CSVConcreteReadSchedulerLike<Scheduler>
            && requires(Scheduler scheduler, bool enabled) {
                { scheduler.set_threading_enabled(enabled) } -> std::same_as<void>;
            };

        static_assert(
            CSVConcreteReadSchedulerLike<SynchronousCSVReadScheduler>,
            "SynchronousCSVReadScheduler must satisfy the concrete read scheduler contract."
        );
#if CSV_ENABLE_THREADS
        static_assert(
            CSVConcreteReadSchedulerLike<ThreadedCSVReadScheduler>,
            "ThreadedCSVReadScheduler must satisfy the concrete read scheduler contract."
        );
#endif
        static_assert(
            CSVReadSchedulerLike<CSVReadScheduler>,
            "CSVReadScheduler must satisfy the reader-facing scheduler contract."
        );
#endif
    }
}
