/**
 * @file JobScheduler.cpp
 * @brief Implements dependency tracking, priority-ordered dispatching, failure
 *        propagation, cancellation, and worker lifecycle.
 *
 * Every public operation locks `mutex_`; worker threads only hold it while
 * mutating bookkeeping, never while running a job function. Finishing a job
 * pushes newly runnable dependents onto the ready queue under the same lock
 * and notifies both the worker and idle condition variables.
 */

#include <Cora/Driver/JobScheduler.h>

#include <algorithm>
#include <chrono>
#include <exception>
#include <stdexcept>
#include <utility>

namespace cora::driver
{
    const char *job_state_name(JobState state) noexcept
    {
        switch (state)
        {
        case JobState::Pending:
            return "pending";
        case JobState::Running:
            return "running";
        case JobState::Succeeded:
            return "succeeded";
        case JobState::Failed:
            return "failed";
        case JobState::Cancelled:
            return "cancelled";
        }
        return "unknown";
    }

    std::size_t JobScheduler::default_worker_count() noexcept
    {
        const unsigned int hardware = std::thread::hardware_concurrency();
        return hardware == 0 ? 1 : static_cast<std::size_t>(hardware);
    }

    JobScheduler::JobScheduler(std::size_t worker_count)
        : worker_count_(worker_count == 0 ? default_worker_count()
                                          : worker_count)
    {
        if (worker_count_ == 0)
        {
            worker_count_ = 1;
        }
        stats_.workers = worker_count_;
        workers_.reserve(worker_count_);
        for (std::size_t index = 0; index < worker_count_; ++index)
        {
            workers_.emplace_back([this] { worker_loop(); });
        }
    }

    JobScheduler::~JobScheduler()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            cancelled_ = true;
            ready_ = {};
            for (auto &[handle, job] : jobs_)
            {
                (void)handle;
                if (job->state == JobState::Pending)
                {
                    job->state = JobState::Cancelled;
                }
            }
        }
        condition_.notify_all();
        for (std::thread &worker : workers_)
        {
            if (worker.joinable())
            {
                worker.join();
            }
        }
    }

    JobHandle JobScheduler::submit(std::string name,
                                   std::function<void()> function,
                                   std::vector<JobHandle> dependencies,
                                   int priority)
    {
        if (!function)
        {
            throw std::invalid_argument("scheduler job requires a callable");
        }

        std::lock_guard<std::mutex> lock(mutex_);
        if (stopping_ || cancelled_)
        {
            return INVALID_JOB;
        }

        auto job = std::make_shared<Job>();
        job->id = next_handle_++;
        job->name = std::move(name);
        job->function = std::move(function);
        job->dependencies = std::move(dependencies);
        job->priority = priority;
        job->sequence = next_sequence_++;
        jobs_.emplace(job->id, job);
        ++stats_.submitted;
        ++pending_;

        bool failed_dependency = false;
        std::string failure_reason;
        for (JobHandle dependency : job->dependencies)
        {
            auto found = jobs_.find(dependency);
            if (found == jobs_.end())
            {
                failed_dependency = true;
                failure_reason = "unknown dependency";
                break;
            }
            const std::shared_ptr<Job> &other = found->second;
            if (other->state == JobState::Failed ||
                other->state == JobState::Cancelled)
            {
                failed_dependency = true;
                failure_reason = "dependency " + other->name + " " +
                                 job_state_name(other->state);
                break;
            }
            if (other->state == JobState::Succeeded)
            {
                continue;
            }
            ++job->unfinished_dependencies;
            other->dependents.push_back(job->id);
        }

        if (failed_dependency)
        {
            finish_locked(job, JobState::Failed, failure_reason);
            return job->id;
        }
        if (job->unfinished_dependencies == 0)
        {
            enqueue_ready_locked(job);
        }
        return job->id;
    }

    void JobScheduler::wait()
    {
        std::unique_lock<std::mutex> lock(mutex_);
        idle_condition_.wait(lock, [this]
                             { return pending_ == 0 && running_ == 0; });
    }

    bool JobScheduler::wait_for(JobHandle handle,
                                std::chrono::milliseconds timeout)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        auto job = find_job_locked(handle);
        if (job == nullptr)
        {
            return false;
        }
        auto done = [&]
        { return is_terminal(job->state); };
        if (timeout.count() < 0)
        {
            idle_condition_.wait(lock, done);
            return true;
        }
        return idle_condition_.wait_for(lock, timeout, done);
    }

    JobState JobScheduler::state(JobHandle handle) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto job = find_job_locked(handle);
        return job == nullptr ? JobState::Cancelled : job->state;
    }

    bool JobScheduler::succeeded(JobHandle handle) const
    {
        return state(handle) == JobState::Succeeded;
    }

    std::string JobScheduler::error(JobHandle handle) const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto job = find_job_locked(handle);
        return job == nullptr ? std::string{} : job->error;
    }

    std::size_t JobScheduler::pending() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return pending_;
    }

    void JobScheduler::cancel()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cancelled_ = true;
        ready_ = {};
        for (auto &[handle, job] : jobs_)
        {
            (void)handle;
            if (job->state == JobState::Pending)
            {
                finish_locked(job, JobState::Cancelled, "cancelled");
            }
        }
        condition_.notify_all();
    }

    JobStats JobScheduler::stats() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        JobStats result = stats_;
        result.queued_peak = stats_.queued_peak;
        result.running_peak = stats_.running_peak;
        return result;
    }

    void JobScheduler::worker_loop()
    {
        for (;;)
        {
            std::shared_ptr<Job> job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                condition_.wait(lock, [this]
                                { return stopping_ || !ready_.empty(); });
                if (stopping_)
                {
                    return;
                }
                const ReadyEntry entry = ready_.top();
                ready_.pop();
                auto found = jobs_.find(entry.handle);
                if (found == jobs_.end())
                {
                    continue;
                }
                job = found->second;
                if (job->state != JobState::Pending || cancelled_)
                {
                    if (job->state == JobState::Pending)
                    {
                        finish_locked(job, JobState::Cancelled, "cancelled");
                    }
                    continue;
                }
                job->state = JobState::Running;
                --pending_;
                ++running_;
                stats_.running_peak =
                    std::max(stats_.running_peak, running_);
            }

            std::string failure;
            JobState result = JobState::Succeeded;
            try
            {
                job->function();
            }
            catch (const std::exception &exception)
            {
                failure = exception.what();
                result = JobState::Failed;
            }
            catch (...)
            {
                failure = "unknown exception";
                result = JobState::Failed;
            }

            {
                std::lock_guard<std::mutex> lock(mutex_);
                --running_;
                finish_locked(job, result, std::move(failure));
            }
        }
    }

    void JobScheduler::enqueue_ready_locked(const std::shared_ptr<Job> &job)
    {
        if (job->state != JobState::Pending || stopping_)
        {
            return;
        }
        ready_.push(ReadyEntry{job->priority, job->sequence, job->id});
        stats_.queued_peak = std::max(stats_.queued_peak, ready_.size());
        condition_.notify_one();
    }

    void JobScheduler::finish_locked(const std::shared_ptr<Job> &job,
                                     JobState state, std::string error)
    {
        if (is_terminal(job->state))
        {
            return;
        }
        const JobState previous = job->state;
        if (previous == JobState::Pending)
        {
            --pending_;
        }
        job->state = state;
        job->error = std::move(error);
        job->function = nullptr;
        ++stats_.completed;
        if (state == JobState::Failed)
        {
            ++stats_.failed;
        }
        else if (state == JobState::Cancelled)
        {
            ++stats_.cancelled;
        }

        if (state != JobState::Succeeded)
        {
            fail_dependents_locked(job, "dependency " + job->name + " " +
                                            job_state_name(state));
        }
        else
        {
            for (JobHandle dependent_handle : job->dependents)
            {
                auto found = jobs_.find(dependent_handle);
                if (found == jobs_.end())
                {
                    continue;
                }
                const std::shared_ptr<Job> &dependent = found->second;
                if (dependent->unfinished_dependencies > 0 &&
                    --dependent->unfinished_dependencies == 0)
                {
                    enqueue_ready_locked(dependent);
                }
            }
        }

        idle_condition_.notify_all();
    }

    void JobScheduler::fail_dependents_locked(const std::shared_ptr<Job> &job,
                                              const std::string &reason)
    {
        for (JobHandle dependent_handle : job->dependents)
        {
            auto found = jobs_.find(dependent_handle);
            if (found == jobs_.end())
            {
                continue;
            }
            const std::shared_ptr<Job> &dependent = found->second;
            if (!is_terminal(dependent->state))
            {
                finish_locked(dependent, JobState::Failed, reason);
            }
        }
    }

    std::shared_ptr<JobScheduler::Job>
    JobScheduler::find_job_locked(JobHandle handle) const
    {
        auto found = jobs_.find(handle);
        return found == jobs_.end() ? nullptr : found->second;
    }

    bool JobScheduler::is_terminal(JobState state) const noexcept
    {
        return state == JobState::Succeeded || state == JobState::Failed ||
               state == JobState::Cancelled;
    }

} // namespace cora::driver
