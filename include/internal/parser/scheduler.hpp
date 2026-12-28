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
#include <memory>
#include <mutex>
#include <thread>
#endif

namespace csv {
    namespace internals {
        /** A reader owns a coordinator only for background handoff. The
         *  coordinator starts its thread on the first request and reuses it
         *  across source windows. Synchronous readers run on the caller.
         */
        class CSVReadScheduler {
        public:
            CSVReadScheduler() noexcept = default;

#if CSV_ENABLE_THREADS
            explicit CSVReadScheduler(bool background)
                : background_(background ? new BackgroundCoordinator() : nullptr) {}

            void run(std::function<void()> task, const std::function<void()>& before_async_run = {}) {
                if (!background_) {
                    task();
                    return;
                }
                background_->submit(task, before_async_run);
            }

            void join() noexcept {
                if (background_) background_->join();
            }

            void shutdown() noexcept {
                if (background_) background_->shutdown();
            }

            // The reader serializes requests and joins before inspecting the
            // exception slot. Moving the coordinator keeps a deferred failure
            // with any rows that must still be delivered before it.
            void clear_exception() noexcept {
                if (background_) background_->exception_ = nullptr;
            }

            std::exception_ptr take_exception() noexcept {
                if (!background_) return nullptr;
                auto failure = background_->exception_;
                background_->exception_ = nullptr;
                return failure;
            }

            void rethrow_exception_if_any() {
#if CSV_EXCEPTIONS_ENABLED
                if (auto failure = take_exception()) std::rethrow_exception(failure);
#endif
            }

        private:
            struct BackgroundCoordinator {
#ifdef CSV_TEST_SCHEDULER_ALLOCATIONS
                static void* operator new(std::size_t size);
                static void operator delete(void* pointer) noexcept;
#endif
                std::thread worker_;
                std::mutex mutex_;
                std::condition_variable condition_;
                std::function<void()> task_;
                std::exception_ptr exception_;
                bool active_ = false;
                bool stopping_ = false;

                ~BackgroundCoordinator() { shutdown(); }

                void submit(std::function<void()>& task, const std::function<void()>& before_async_run) {
                    join();
                    exception_ = nullptr;

                    // Start the coordinator before the callback can mark a queue
                    // waitable. A failed thread launch leaves no work outstanding.
                    if (!worker_.joinable()) {
                        worker_ = std::thread([this] { coordinate(); });
                    }
                    if (before_async_run) before_async_run();

                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        task_.swap(task);
                        active_ = true;
                    }
                    condition_.notify_one();
                }

                void join() noexcept {
                    if (!worker_.joinable()) return;
                    std::unique_lock<std::mutex> lock(mutex_);
                    condition_.wait(lock, [this] { return !active_; });
                }

                void shutdown() noexcept {
                    if (!worker_.joinable()) return;
                    join();
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        stopping_ = true;
                    }
                    condition_.notify_one();
                    worker_.join();
                    stopping_ = false;
                }

                void coordinate() noexcept {
                    std::unique_lock<std::mutex> lock(mutex_);
                    for (;;) {
                        condition_.wait(lock, [this] { return active_ || stopping_; });
                        if (stopping_) return;
                        {
                            std::function<void()> task;
                            task.swap(task_);
                            lock.unlock();
                            CSV_TRY { task(); }
                            CSV_CATCH((...), { exception_ = std::current_exception(); })
                            // Release captures before making completion observable.
                        }
                        lock.lock();
                        active_ = false;
                        condition_.notify_one();
                    }
                }
            };

            std::unique_ptr<BackgroundCoordinator> background_;
#else
            explicit CSVReadScheduler(bool) noexcept {}
            void run(std::function<void()> task, const std::function<void()>& = {}) { task(); }
            void join() noexcept {}
            void shutdown() noexcept {}
            void rethrow_exception_if_any() {}
#endif
        };

#ifdef CSV_HAS_CXX20
        static_assert(requires(CSVReadScheduler scheduler, CSVReadScheduler other, std::function<void()> task) {
            { scheduler = CSVReadScheduler(true) } -> std::same_as<CSVReadScheduler&>;
            { scheduler = std::move(other) } noexcept -> std::same_as<CSVReadScheduler&>;
            { scheduler.run(task, task) } -> std::same_as<void>;
            { scheduler.join() } noexcept -> std::same_as<void>;
            { scheduler.shutdown() } noexcept -> std::same_as<void>;
            { scheduler.rethrow_exception_if_any() } -> std::same_as<void>;
#if CSV_ENABLE_THREADS
            { scheduler.run(task) } -> std::same_as<void>;
            { scheduler.clear_exception() } noexcept -> std::same_as<void>;
            { scheduler.take_exception() } noexcept -> std::same_as<std::exception_ptr>;
#endif
        }, "CSVReadScheduler must satisfy the reader-facing scheduler contract.");
#endif
    }
}
