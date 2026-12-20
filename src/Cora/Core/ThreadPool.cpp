/**
 * @file ThreadPool.cpp
 * @brief Implements the dynamic worker pool and quiescence wait.
 */

#include <Cora/Core/ThreadPool.h>

#include <algorithm>
#include <utility>

namespace cora::core {

std::size_t WorkerPool::default_worker_count() noexcept {
    const unsigned hardware = std::thread::hardware_concurrency();
    return hardware == 0 ? 1 : static_cast<std::size_t>(hardware);
}

WorkerPool::WorkerPool(std::size_t worker_count) {
    worker_count_ = worker_count == 0 ? default_worker_count() : worker_count;
    if (worker_count_ == 0) {
        worker_count_ = 1;
    }
    workers_.reserve(worker_count_);
    for (std::size_t index = 0; index < worker_count_; ++index) {
        workers_.emplace_back([this] { workerLoop(); });
    }
}

WorkerPool::~WorkerPool() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    work_cv_.notify_all();
    for (std::thread& worker : workers_) {
        if (worker.joinable()) {
            worker.join();
        }
    }
}

void WorkerPool::submit(std::function<void()> task) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_) {
            return;
        }
        // Publish the task before counting it. If allocating the deque node
        // throws, `pending_` must stay unchanged so `wait_idle()` cannot hang.
        tasks_.push_back(std::move(task));
        ++pending_;
    }
    work_cv_.notify_one();
}

void WorkerPool::wait_idle() {
    std::exception_ptr failure;
    {
        std::unique_lock<std::mutex> lock(mutex_);
        idle_cv_.wait(lock, [this] { return pending_ == 0; });
        failure = std::exchange(error_, nullptr);
    }
    if (failure) {
        std::rethrow_exception(failure);
    }
}

void WorkerPool::workerLoop() {
    for (;;) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            work_cv_.wait(lock, [this] {
                return stopping_ || !tasks_.empty();
            });
            if (tasks_.empty()) {
                if (stopping_) {
                    return;
                }
                continue;
            }
            task = std::move(tasks_.front());
            tasks_.pop_front();
        }

        try {
            task();
        } catch (...) {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!error_) {
                error_ = std::current_exception();
            }
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            --pending_;
            if (pending_ == 0) {
                idle_cv_.notify_all();
            }
        }
    }
}

}  // namespace cora::core
