#include <Cora/Driver/JobScheduler.h>

#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>
#include <vector>

using cora::driver::JobScheduler;
using cora::driver::JobState;
using cora::driver::JobStats;

TEST_CASE("JobScheduler executes independent jobs on its worker pool",
          "[driver][scheduler]")
{
    JobScheduler scheduler(4);
    REQUIRE(scheduler.worker_count() == 4);

    std::atomic<int> counter{0};
    for (int index = 0; index < 16; ++index)
    {
        scheduler.submit("worker", [&counter] { counter.fetch_add(1); });
    }
    scheduler.wait();

    REQUIRE(counter.load() == 16);
    const JobStats stats = scheduler.stats();
    REQUIRE(stats.workers == 4);
    REQUIRE(stats.submitted == 16);
    REQUIRE(stats.completed == 16);
    REQUIRE(stats.failed == 0);
}

TEST_CASE("JobScheduler honors dependencies", "[driver][scheduler]")
{
    JobScheduler scheduler(2);
    std::atomic<bool> first_ran{false};
    std::atomic<bool> second_observed_first{false};

    const auto first = scheduler.submit(
        "first", [&first_ran] { first_ran.store(true); });
    const auto second = scheduler.submit(
        "second",
        [&first_ran, &second_observed_first]
        { second_observed_first.store(first_ran.load()); },
        {first});
    scheduler.wait();

    REQUIRE(first_ran.load());
    REQUIRE(second_observed_first.load());
    REQUIRE(scheduler.succeeded(first));
    REQUIRE(scheduler.succeeded(second));
}

TEST_CASE("JobScheduler propagates failures to dependents",
          "[driver][scheduler]")
{
    JobScheduler scheduler(2);
    const auto failing = scheduler.submit(
        "failing", [] { throw std::runtime_error("boom"); });
    const auto dependent = scheduler.submit(
        "dependent", [] {}, {failing});
    scheduler.wait();

    REQUIRE(scheduler.state(failing) == JobState::Failed);
    REQUIRE(scheduler.state(dependent) == JobState::Failed);
    REQUIRE(scheduler.error(failing).find("boom") != std::string::npos);
    REQUIRE(scheduler.error(dependent).find("dependency") != std::string::npos);
    REQUIRE(scheduler.stats().failed == 2);
}

TEST_CASE("JobScheduler waits for dynamically submitted jobs",
          "[driver][scheduler]")
{
    JobScheduler scheduler(2);
    std::atomic<int> counter{0};
    scheduler.submit(
        "parent",
        [&scheduler, &counter]
        {
            counter.fetch_add(1);
            scheduler.submit("child", [&counter] { counter.fetch_add(1); });
        });
    scheduler.wait();

    REQUIRE(counter.load() == 2);
    REQUIRE(scheduler.pending() == 0);
}

TEST_CASE("wait_for reports completion without tearing down the scheduler",
          "[driver][scheduler]")
{
    JobScheduler scheduler(1);
    const auto handle = scheduler.submit("quick", [] {});
    REQUIRE(scheduler.wait_for(handle, std::chrono::seconds(5)));
    REQUIRE(scheduler.succeeded(handle));
}
