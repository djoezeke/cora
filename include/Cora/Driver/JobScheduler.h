/**
 * @file JobScheduler.h
 * @brief Defines the dependency-aware thread pool used for parallel parse and
 *        lower phases.
 *
 * Jobs carry prerequisite handles and become runnable only after every
 * prerequisite succeeds. Failures propagate to dependents, `wait()` also covers
 * jobs submitted dynamically by other jobs, and ready jobs are dequeued by
 * priority then FIFO sequence.
 */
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

/** @brief Command-line driver and parallel job scheduling. */
namespace cora::driver
{

    using JobHandle = std::uint64_t; ///< Stable job identifier.
    inline constexpr JobHandle INVALID_JOB = 0; ///< Sentinel for "no job".

    /**
     * @brief Lifecycle of one scheduled job.
     */
    enum class JobState : std::uint8_t
    {
        Pending,   ///< Waiting for prerequisites or a worker.
        Running,   ///< Executing on a worker thread.
        Succeeded, ///< Function returned without throwing.
        Failed,    ///< Function threw; error text is retained.
        Cancelled, ///< Cancelled before execution.
    };

    /**
     * @brief Returns a stable lowercase name for `state`.
     *
     * @param[in] state Job state.
     * @return Static name such as `"pending"` or `"succeeded"`.
     */
    [[nodiscard]] const char *job_state_name(JobState state) noexcept;

    /**
     * @brief Aggregate scheduler counters.
     */
    struct JobStats
    {
        std::size_t submitted = 0; ///< Jobs accepted by `submit`.
        std::size_t completed = 0; ///< Jobs that reached a terminal state.
        std::size_t failed = 0;    ///< Jobs that threw or inherited failure.
        std::size_t cancelled = 0; ///< Jobs cancelled before running.
        std::size_t queued_peak = 0; ///< Maximum ready-queue depth observed.
        std::size_t running_peak = 0; ///< Maximum concurrent running jobs.
        std::size_t workers = 0; ///< Worker thread count.
    };

    // -----------------------------------------------------------------------
    // JobScheduler
    //
    // A small dependency-aware thread pool. Jobs are submitted with a list of
    // prerequisite handles; a job becomes runnable only after all of its
    // prerequisites succeed. Failures propagate to dependents, and `wait()`
    // covers jobs submitted dynamically by other jobs.
    // -----------------------------------------------------------------------
    /**
     * @brief Dependency-aware thread pool.
     *
     * All bookkeeping is mutex-protected. Destructor cancels pending work and
     * joins workers; running jobs are allowed to finish. A scheduler is not
     * copyable.
     */
    class JobScheduler
    {
    public:
        /**
         * @brief Creates a scheduler with `worker_count` threads.
         *
         * @param[in] worker_count Thread count; zero selects
         *        `default_worker_count()`.
         */
        explicit JobScheduler(std::size_t worker_count = 0);
        /// @brief Cancels pending work and joins every worker.
        ~JobScheduler();

        JobScheduler(const JobScheduler &) = delete; ///< Owns threads; not copyable.
        JobScheduler &operator=(const JobScheduler &) = delete; ///< Owns threads; not copyable.

        /**
         * @brief Returns the hardware-based default worker count.
         *
         * @return At least one worker, bounded by the hardware concurrency.
         */
        [[nodiscard]] static std::size_t default_worker_count() noexcept;

        /**
         * @brief Submits a job.
         *
         * The job runs after every dependency succeeds. If the scheduler is
         * stopping or cancelled, `INVALID_JOB` is returned.
         *
         * @param[in] name Diagnostic label.
         * @param[in] function Work to execute; must be callable.
         * @param[in] dependencies Prerequisite handles.
         * @param[in] priority Higher values run first among ready jobs.
         * @return Handle for state queries and dependency lists, or
         *         `INVALID_JOB` when the scheduler is stopping.
         * @throws std::invalid_argument When `function` is empty.
         */
        JobHandle submit(std::string name, std::function<void()> function,
                         std::vector<JobHandle> dependencies = {},
                         int priority = 0);

        /// @brief Waits until no job is pending or running.
        void wait();
        /**
         * @brief Waits for one job to reach a terminal state.
         *
         * @param[in] handle Job to wait for.
         * @param[in] timeout Maximum wait; negative means no limit.
         * @return True when the job is terminal (success, failure, or cancel).
         */
        bool wait_for(JobHandle handle,
                      std::chrono::milliseconds timeout =
                          std::chrono::milliseconds(-1));

        /**
         * @brief Returns the current state of `handle`.
         *
         * @param[in] handle Job handle.
         * @return State; `Cancelled` for an unknown handle.
         */
        [[nodiscard]] JobState state(JobHandle handle) const;
        /**
         * @brief Returns true when `handle` completed successfully.
         *
         * @param[in] handle Job handle.
         * @return True only for `JobState::Succeeded`.
         */
        [[nodiscard]] bool succeeded(JobHandle handle) const;
        /**
         * @brief Returns the failure text for `handle`.
         *
         * @param[in] handle Job handle.
         * @return Error text, or an empty string when none was recorded.
         */
        [[nodiscard]] std::string error(JobHandle handle) const;
        /**
         * @brief Returns the number of pending or running jobs.
         *
         * @return Outstanding job count.
         */
        [[nodiscard]] std::size_t pending() const;
        /// @brief Returns the configured worker count.
        [[nodiscard]] std::size_t worker_count() const noexcept
        {
            return worker_count_;
        }

        /// @brief Cancels every job that has not started.
        void cancel();
        /// @brief Returns a snapshot of the scheduler counters.
        [[nodiscard]] JobStats stats() const;

    private:
        /**
         * @brief One job and its dependency bookkeeping.
         */
        struct Job
        {
            JobHandle id = INVALID_JOB; ///< Unique handle.
            std::string name; ///< Diagnostic label.
            std::function<void()> function; ///< Work to execute.
            JobState state = JobState::Pending; ///< Current lifecycle state.
            std::vector<JobHandle> dependencies; ///< Unfinished prerequisites.
            std::vector<JobHandle> dependents; ///< Jobs waiting on this one.
            std::size_t unfinished_dependencies = 0; ///< Prerequisite count.
            int priority = 0; ///< Ready-queue priority.
            std::uint64_t sequence = 0; ///< FIFO tie-breaker.
            std::string error; ///< Failure text for dependents.
        };

        /**
         * @brief Ready-queue entry ordered by priority then submission order.
         */
        struct ReadyEntry
        {
            int priority = 0; ///< Higher runs first.
            std::uint64_t sequence = 0; ///< Lower runs first at equal priority.
            JobHandle handle = INVALID_JOB; ///< Job to run.

            /**
             * @brief Priority-queue ordering (largest priority first, then FIFO).
             *
             * @param[in] other Entry to compare with.
             * @return True when `*this` should run after `other`.
             */
            [[nodiscard]] bool operator<(const ReadyEntry &other) const noexcept
            {
                if (priority != other.priority)
                {
                    return priority < other.priority;
                }
                return sequence > other.sequence;
            }
        };

        /// @brief Worker main loop; exits when stopping and idle.
        void worker_loop();
        /**
         * @brief Marks a job ready and pushes it on the ready queue.
         *
         * @param[in] job Job that just became runnable.
         */
        void enqueue_ready_locked(const std::shared_ptr<Job> &job);
        /**
         * @brief Transitions a job to a terminal state and wakes waiters.
         *
         * @param[in] job Job to finish.
         * @param[in] state Terminal state.
         * @param[in] error Failure text, if any.
         */
        void finish_locked(const std::shared_ptr<Job> &job, JobState state,
                           std::string error);
        /**
         * @brief Fails every transitive dependent of a failed job.
         *
         * @param[in] job Failed job.
         * @param[in] reason Failure text propagated to dependents.
         */
        void fail_dependents_locked(const std::shared_ptr<Job> &job,
                                    const std::string &reason);
        /**
         * @brief Finds a job while the mutex is held.
         *
         * @param[in] handle Job handle.
         * @return Shared job, or null when unknown.
         */
        [[nodiscard]] std::shared_ptr<Job> find_job_locked(JobHandle handle) const;
        /**
         * @brief Returns true for success, failure, and cancellation.
         *
         * @param[in] state State to test.
         * @return True when no further transition is expected.
         */
        [[nodiscard]] bool is_terminal(JobState state) const noexcept;

        mutable std::mutex mutex_; ///< Guards every field below.
        std::condition_variable condition_; ///< Wakes workers when work arrives.
        std::condition_variable idle_condition_; ///< Wakes `wait()` callers.
        std::unordered_map<JobHandle, std::shared_ptr<Job>> jobs_; ///< Live job records.
        std::priority_queue<ReadyEntry> ready_; ///< Runnable jobs.
        std::vector<std::thread> workers_; ///< Worker threads.
        std::size_t worker_count_ = 1; ///< Configured worker count.
        std::size_t pending_ = 0; ///< Jobs not yet terminal.
        std::size_t running_ = 0; ///< Jobs currently executing.
        std::uint64_t next_handle_ = 1; ///< Next job handle; never reused.
        std::uint64_t next_sequence_ = 0; ///< Next FIFO sequence number.
        bool stopping_ = false; ///< True during destruction.
        bool cancelled_ = false; ///< True after `cancel()`.
        JobStats stats_; ///< Aggregate counters.
    };

} // namespace cora::driver

#endif // CORA_DRIVER_JOBSCHEDULER_H
