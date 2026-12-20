/**
 * @file ThreadPool.h
 * @brief Declares the dynamic worker pool used by parallel front-end and
 *        semantic-analysis jobs.
 *
 * Tasks may submit more tasks while running. `wait_idle()` waits until every
 * queued and running task, including dynamically submitted work, has
 * completed. Exceptions thrown by tasks are captured and rethrown on the
 * waiting thread after quiescence.
 */
#ifndef CORA_CORE_THREADPOOL_H
#define CORA_CORE_THREADPOOL_H

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace cora::core {

/**
 * @brief Dynamic task pool with quiescence tracking.
 */
class WorkerPool final {
   public:
    /**
     * @brief Creates a pool.
     *
     * @param[in] worker_count Thread count; zero uses the hardware concurrency
     *        (at least one worker).
     */
    explicit WorkerPool(std::size_t worker_count = 0);
    ~WorkerPool();

    WorkerPool(const WorkerPool&) = delete;
    WorkerPool& operator=(const WorkerPool&) = delete;

    /// @brief Returns the hardware-based default worker count.
    [[nodiscard]] static std::size_t default_worker_count() noexcept;

    /// @brief Returns the configured worker count.
    [[nodiscard]] std::size_t worker_count() const noexcept {
        return worker_count_;
    }

    /**
     * @brief Enqueues a task.
     *
     * @param[in] task Work to execute; must be callable.
     */
    void submit(std::function<void()> task);

    /**
     * @brief Waits until no task is queued or running.
     *
     * Rethrows the first exception captured from a task, if any.
     */
    void wait_idle();

   private:
    void workerLoop();

    std::size_t worker_count_ = 1;
    std::mutex mutex_;
    std::condition_variable work_cv_;
    std::condition_variable idle_cv_;
    std::deque<std::function<void()>> tasks_;
    std::vector<std::thread> workers_;
    std::size_t pending_ = 0;
    bool stopping_ = false;
    std::exception_ptr error_;
};

}  // namespace cora::core

#endif  // CORA_CORE_THREADPOOL_H
