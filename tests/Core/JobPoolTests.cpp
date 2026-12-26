#include "Pikzel/Core/Async.h"
#include "Pikzel/Core/JobGroup.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/ParallelFor.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

namespace pk = Pikzel;

// A deadlock in the scheduler shows as a hang, which the [jobs] tag's CTest timeout turns into a
// failure (see tests/CMakeLists.txt).

namespace {

// Runs a job that starts depth - 1 more levels of jobs, fanOut at each level, waiting for them,
// and counts every job run.
void
RunNested(pk::JobPool& pool, const int depth, const int fanOut, std::atomic<int>& count) {
   ++count;
   if (depth == 0) {
      return;
   }
   pk::JobGroup group(pool);
   for (int i = 0; i < fanOut; ++i) {
      group.Run([&pool, depth, fanOut, &count] {
         RunNested(pool, depth - 1, fanOut, count);
      });
   }
   group.Wait();
}

}


TEST_CASE("A pool reports its threads and concurrency", "[core][jobs]") {
   const pk::JobPool none({.threadCount = 0});
   CHECK(none.GetThreadCount() == 0);
   CHECK(none.GetConcurrency() == 1);

   const pk::JobPool three({.threadCount = 3});
   CHECK(three.GetThreadCount() == 3);
   CHECK(three.GetConcurrency() == 4);
}


TEST_CASE("ParallelFor visits every index exactly once", "[core][jobs]") {
   const uint32_t threadCount = GENERATE(0u, 1u, 4u);
   const std::size_t count = GENERATE(std::size_t{0}, std::size_t{1}, std::size_t{3}, std::size_t{1000}, std::size_t{100'000});
   const std::size_t grainSize = GENERATE(std::size_t{0}, std::size_t{1}, std::size_t{7}, std::size_t{64});
   CAPTURE(threadCount, count, grainSize);

   pk::JobPool pool({.threadCount = threadCount});
   std::vector<std::atomic<int>> visits(count);
   std::atomic<bool> isRangeWrong = false;
   pk::ParallelFor(pool, count, grainSize, [&](const std::size_t begin, const std::size_t end) {
      // Every range but the last is exactly grainSize long (a grain size of 0 counts as 1).
      const std::size_t rangeSize = grainSize == 0 ? 1 : grainSize;
      if (begin >= end || begin % rangeSize != 0 || (end - begin != rangeSize && end != count)) {
         isRangeWrong = true;
      }
      for (std::size_t i = begin; i < end; ++i) {
         ++visits[i];
      }
   });

   CHECK_FALSE(isRangeWrong);
   std::size_t wrongCount = 0;
   for (const std::atomic<int>& visit : visits) {
      wrongCount += visit.load() != 1 ? 1 : 0;
   }
   CHECK(wrongCount == 0);
}


TEST_CASE("ParallelFor spreads work across the workers", "[core][jobs]") {
   // Each range takes long enough that one thread cannot claim them all before the others start.
   pk::JobPool pool({.threadCount = 3});
   std::vector<std::thread::id> threads(64);
   pk::ParallelFor(pool, threads.size(), 1, [&](const std::size_t begin, const std::size_t end) {
      for (std::size_t i = begin; i < end; ++i) {
         threads[i] = std::this_thread::get_id();
         std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
   });
   std::vector<std::thread::id> distinct;
   for (const std::thread::id id : threads) {
      if (std::ranges::find(distinct, id) == distinct.end()) {
         distinct.push_back(id);
      }
   }
   CHECK(distinct.size() > 1);
}


TEST_CASE("A group runs every job before Wait returns", "[core][jobs]") {
   const uint32_t threadCount = GENERATE(0u, 1u, 4u);
   CAPTURE(threadCount);
   pk::JobPool pool({.threadCount = threadCount});

   // Plain (not atomic) writes to separate elements, read after Wait: Wait makes the jobs' writes
   // visible to the waiting thread.
   std::vector<int> results(500, 0);
   pk::JobGroup group(pool);
   for (std::size_t i = 0; i < results.size(); ++i) {
      group.Run([&results, i] {
         results[i] = static_cast<int>(i) * 2;
      });
   }
   group.Wait();
   CHECK(group.IsDone());

   std::size_t wrongCount = 0;
   for (std::size_t i = 0; i < results.size(); ++i) {
      wrongCount += results[i] != static_cast<int>(i) * 2 ? 1 : 0;
   }
   CHECK(wrongCount == 0);

   // The group can be used again.
   std::atomic<int> count = 0;
   for (int i = 0; i < 10; ++i) {
      group.Run([&count] {
         ++count;
      });
   }
   group.Wait();
   CHECK(count == 10);
}


TEST_CASE("A pool with no workers runs jobs in order on the waiting thread", "[core][jobs]") {
   pk::JobPool pool({.threadCount = 0});
   const std::thread::id caller = std::this_thread::get_id();
   std::vector<int> order;
   bool isOnCaller = true;
   pk::JobGroup group(pool);
   for (int i = 0; i < 5; ++i) {
      group.Run([&, i] {
         order.push_back(i);
         isOnCaller = isOnCaller && std::this_thread::get_id() == caller;
      });
   }
   CHECK(order.empty());
   group.Wait();
   CHECK(order == std::vector{0, 1, 2, 3, 4});
   CHECK(isOnCaller);
}


TEST_CASE("Jobs that wait for jobs they start do not deadlock", "[core][jobs]") {
   // With one worker or none, every job's children can only run because the waiting thread runs
   // them itself.
   const uint32_t threadCount = GENERATE(0u, 1u, 2u, 8u);
   CAPTURE(threadCount);
   pk::JobPool pool({.threadCount = threadCount});
   std::atomic<int> count = 0;
   RunNested(pool, 3, 6, count);
   // 1 + 6 + 36 + 216
   CHECK(count == 259);
}


TEST_CASE("Many small jobs, many times", "[core][jobs]") {
   // A stress test of queuing, stealing and sleeping: tiny jobs leave workers idle and waking
   // constantly, and jobs starting jobs fill the workers' own deques for others to steal from.
   pk::JobPool pool({.threadCount = 4});
   std::atomic<int> count = 0;
   for (int iteration = 0; iteration < 200; ++iteration) {
      pk::JobGroup group(pool);
      for (int i = 0; i < 100; ++i) {
         group.Run([&pool, &count] {
            ++count;
            pk::JobGroup inner(pool);
            for (int j = 0; j < 4; ++j) {
               inner.Run([&count] {
                  ++count;
               });
            }
         });
      }
      group.Wait();
   }
   CHECK(count == 200 * 100 * 5);
}


TEST_CASE("Wait rethrows the first exception, after every job has run", "[core][jobs]") {
   const uint32_t threadCount = GENERATE(0u, 3u);
   CAPTURE(threadCount);
   pk::JobPool pool({.threadCount = threadCount});
   std::atomic<int> count = 0;
   pk::JobGroup group(pool);
   for (int i = 0; i < 20; ++i) {
      group.Run([&count, i] {
         ++count;
         if (i % 5 == 0) {
            throw std::runtime_error("job failed");
         }
      });
   }
   CHECK_THROWS_AS(group.Wait(), std::runtime_error);
   CHECK(count == 20);
   // Rethrown once only.
   CHECK_NOTHROW(group.Wait());
}


TEST_CASE("A group destroyed without Wait does not throw", "[core][jobs]") {
   pk::JobPool pool({.threadCount = 2});
   CHECK_NOTHROW([&] {
      pk::JobGroup group(pool);
      group.Run([] {
         throw std::runtime_error("nobody waits for this");
      });
   }());
}


TEST_CASE("ParallelFor rethrows an exception from its body", "[core][jobs]") {
   const uint32_t threadCount = GENERATE(0u, 3u);
   CAPTURE(threadCount);
   pk::JobPool pool({.threadCount = threadCount});
   std::atomic<int> visited = 0;
   CHECK_THROWS_AS(pk::ParallelFor(pool, 100, 1, [&](const std::size_t begin, const std::size_t) {
                      ++visited;
                      if (begin == 42) {
                         throw std::runtime_error("range failed");
                      }
                   }),
                   std::runtime_error);
   // The other ranges still ran.
   CHECK(visited == 100);
}


TEST_CASE("Async returns a future for the result or the exception", "[core][jobs]") {
   const uint32_t threadCount = GENERATE(0u, 2u);
   CAPTURE(threadCount);
   pk::JobPool pool({.threadCount = threadCount});

   std::future<int> answer = pk::Async(pool, [] {
      return 42;
   });
   CHECK(answer.get() == 42);

   // Move-only results and captures.
   auto owned = std::make_unique<int>(7);
   std::future<std::unique_ptr<int>> moved = pk::Async(pool, [owned = std::move(owned)]() mutable {
      return std::move(owned);
   });
   CHECK(*moved.get() == 7);

   std::future<void> failed = pk::Async(pool, [] {
      throw std::runtime_error("background work failed");
   });
   CHECK_THROWS_AS(failed.get(), std::runtime_error);
}


TEST_CASE("Destroying a pool abandons queued background jobs", "[core][jobs]") {
   auto pool = std::make_unique<pk::JobPool>(pk::JobPoolSettings{.threadCount = 1});
   std::atomic<bool> isStarted = false;
   std::atomic<bool> isReleased = false;
   std::future<void> running = pk::Async(*pool, [&] {
      isStarted = true;
      while (!isReleased) {
         std::this_thread::yield();
      }
   });
   while (!isStarted) {
      std::this_thread::yield();
   }
   // Queued behind the running job, on the only worker.
   std::future<int> queued = pk::Async(*pool, [] {
      return 1;
   });

   std::jthread releaser([&] {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      isReleased = true;
   });
   // Waits for the running job, which the releaser lets finish.
   pool.reset();

   CHECK_NOTHROW(running.get());
   // The worker was told to stop while its job ran, so it is unlikely to have taken the queued job
   // before stopping, but it may have: either outcome is correct, and neither may hang.
   // (Taken outside CHECK, which would report the exception as a failure itself.)
   try {
      const int result = queued.get();
      CHECK(result == 1);
   } catch (const std::future_error& e) {
      CHECK(e.code() == std::future_errc::broken_promise);
   }
}
