#ifndef CORA_DRIVER_JOBSCHEDULER_H
#define CORA_DRIVER_JOBSCHEDULER_H

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace cora::driver
{

    using JobHandle = std::uint64_t;
    inline constexpr JobHandle INVALID_JOB = 0;

    enum class JobState : std::uint8_t
    {
        Pending,
        Running,
        Succeeded,
        Failed,
        Cancelled,
    };

    [[nodiscard]] const char *job_state_name(JobState state) noexcept;

    struct JobStats
    {
        std::size_t submitted = 0;
        std::size_t completed = 0;
        std::size_t failed = 0;
        std::size_t cancelled = 0;
        std::size_t queued_peak = 0;
        std::size_t running_peak = 0;
        std::size_t workers = 0;
    };

    // -----------------------------------------------------------------------
    // JobScheduler
    //
    // A small dependency-aware thread pool. Jobs are submitted with a list of
    // prerequisite handles; a job becomes runnable only after all of its
    // prerequisites succeed. Failures propagate to dependents, and `wait()`
    // covers jobs submitted dynamically by other jobs.
    // -----------------------------------------------------------------------
    class JobScheduler
    {
    public:
        explicit JobScheduler(std::size_t worker_count = 0);
        ~JobScheduler();

        JobScheduler(const JobScheduler &) = delete;
        JobScheduler &operator=(const JobScheduler &) = delete;

        [[nodiscard]] static std::size_t default_worker_count() noexcept;

        JobHandle submit(std::string name, std::function<void()> function,
                         std::vector<JobHandle> dependencies = {},
                         int priority = 0);

        void wait();
        bool wait_for(JobHandle handle,
                      std::chrono::milliseconds timeout =
                          std::chrono::milliseconds(-1));

        [[nodiscard]] JobState state(JobHandle handle) const;
        [[nodiscard]] bool succeeded(JobHandle handle) const;
        [[nodiscard]] std::string error(JobHandle handle) const;
        [[nodiscard]] std::size_t pending() const;
        [[nodiscard]] std::size_t worker_count() const noexcept
        {
            return worker_count_;
        }

        void cancel();
        [[nodiscard]] JobStats stats() const;

    private:
        struct Job
        {
            JobHandle id = INVALID_JOB;
            std::string name;
            std::function<void()> function;
            JobState state = JobState::Pending;
            std::vector<JobHandle> dependencies;
            std::vector<JobHandle> dependents;
            std::size_t unfinished_dependencies = 0;
            int priority = 0;
            std::uint64_t sequence = 0;
            std::string error;
        };

        struct ReadyEntry
        {
            int priority = 0;
            std::uint64_t sequence = 0;
            JobHandle handle = INVALID_JOB;

            [[nodiscard]] bool operator<(const ReadyEntry &other) const noexcept
            {
                if (priority != other.priority)
                {
                    return priority < other.priority;
                }
                return sequence > other.sequence;
            }
        };

        void worker_loop();
        void enqueue_ready_locked(const std::shared_ptr<Job> &job);
        void finish_locked(const std::shared_ptr<Job> &job, JobState state,
                           std::string error);
        void fail_dependents_locked(const std::shared_ptr<Job> &job,
                                    const std::string &reason);
        [[nodiscard]] std::shared_ptr<Job> find_job_locked(JobHandle handle) const;
        [[nodiscard]] bool is_terminal(JobState state) const noexcept;

        mutable std::mutex mutex_;
        std::condition_variable condition_;
        std::condition_variable idle_condition_;
        std::unordered_map<JobHandle, std::shared_ptr<Job>> jobs_;
        std::priority_queue<ReadyEntry> ready_;
        std::vector<std::thread> workers_;
        std::size_t worker_count_ = 1;
        std::size_t pending_ = 0;
        std::size_t running_ = 0;
        std::uint64_t next_handle_ = 1;
        std::uint64_t next_sequence_ = 0;
        bool stopping_ = false;
        bool cancelled_ = false;
        JobStats stats_;
    };

} // namespace cora::driver

#endif // CORA_DRIVER_JOBSCHEDULER_H
