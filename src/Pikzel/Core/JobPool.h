#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

// A pool of worker threads that run jobs (see docs/JobSystem.md).
//
// A job is a small piece of work, such as posing a range of characters, handed to the pool to run
// on whichever thread is free. A program makes its pools and passes them, by reference, to what
// uses them; there is no global pool. An engine usually wants two: one for frame work, which is
// short and waited for within the frame, and one for background work (loading, compiling), which
// may block on I/O and must not hold up a frame.
//
// Jobs are not handed to the pool on their own. They are run through a JobGroup (JobGroup.h),
// which waits for them, through ParallelFor (ParallelFor.h), or through Async, whose future
// carries the result. That way, something always knows when a job is done.
//
// Work stealing
// -------------
// Each worker has its own deque of jobs. A job that a worker submits (one job starting others)
// goes on the back of the worker's own deque, and a worker takes its next job from the back too:
// newest first, while what the job works on is likely still in the cache, and so that nested
// work is finished before more is started. A worker whose deque is empty steals from the front
// of another's: the oldest job there, which is usually the start of a large piece of work. Jobs
// submitted by threads that are not workers (the main thread) go on a shared queue, which workers
// look at before stealing.
//
// Each deque is guarded by a mutex. The owner is almost always the only thread that takes it, so
// it costs little; a lock-free deque (Chase-Lev) would avoid even that, but its memory ordering
// is subtle, and ParallelFor keeps job counts low enough that the locks do not show.
//
// A worker with nothing to do sleeps on a condition variable until a job is submitted.
//
// Waiting
// -------
// A thread that waits for jobs runs queued jobs itself until those it waits for are done (see
// JobGroup::Wait). So a pool of N workers runs N + 1 jobs at once while something waits on it,
// and a pool with no workers is valid: every job then runs on the thread that waits, in the order
// it was submitted, which is what tests and single-threaded programs want.
//
// Shutdown
// --------
// The pool's destructor stops its workers once each has finished the job it is running, and
// abandons jobs still queued: an Async future whose job never ran reports
// std::future_errc::broken_promise. Every JobGroup must be gone before the pool is, which the
// destructor asserts: make the pool before anything that runs jobs on it. Work that should stop
// early is told to by its owner, through a std::stop_token it captures.
namespace Pikzel {

// A job: something to call once, on whichever thread runs it. move_only_function, rather than
// std::function, so that a job can own what it captures (a std::packaged_task, a unique_ptr).
using Job = std::move_only_function<void()>;

struct JobPoolSettings {
   // The workers are named "<name> <number>" in the profiler, such as "Frame worker 3".
   std::string name = "Worker";
   // How many worker threads to start. With none, jobs run on the thread that waits for them.
   uint32_t threadCount = 0;
};

class JobPool {
public:
   explicit JobPool(const JobPoolSettings& settings = {});
   ~JobPool();

   // Workers refer to the pool, so it stays where it is.
   JobPool(const JobPool&) = delete;
   JobPool& operator=(const JobPool&) = delete;
   JobPool(JobPool&&) = delete;
   JobPool& operator=(JobPool&&) = delete;

   // One worker for each hardware thread but one: the size of a pool for frame work, which uses
   // every core while the main thread, the last, waits on it.
   static uint32_t GetFrameThreadCount();

   uint32_t GetThreadCount() const;

   // How many threads can run the pool's jobs at once while one waits: the workers, plus the
   // thread waiting. How many pieces to split work into.
   uint32_t GetConcurrency() const;

   // Runs function (callable with no arguments) on a worker, and returns a future for what it
   // returns, or what it throws. For background work whose result is collected later, such as a
   // compile. A pool with no workers runs it straight away, on the calling thread.
   template<typename Function>
   auto Async(Function function) -> std::future<std::invoke_result_t<Function&>>;

private:
   friend class JobGroup;

   struct Worker {
      std::mutex mutex;
      std::deque<Job> jobs;
   };

   // Queues job: on the calling worker's own deque, or on the shared queue for other threads.
   void Submit(Job job);

   // Takes a queued job, if there is one: the calling worker's newest, else the shared queue's
   // oldest, else another worker's oldest.
   bool TryTakeJob(Job& job);

   // Takes a queued job and runs it on the calling thread. Returns false if there was none. For
   // workers, and for threads that wait (see JobGroup::Wait).
   bool TryRunJob();

   // Sleeps until a job is queued or isDone returns true. For threads that wait for jobs that
   // other threads are running.
   void SleepUntil(const std::function<bool()>& isDone);

   // Wakes threads sleeping in SleepUntil, for when what they wait for may have happened.
   void WakeWaiters();

   void RunWorker(std::stop_token stopToken, uint32_t index);

   const std::string m_Name;
   // Kept apart from m_Threads, which the destructor empties while jobs may still be asking.
   const uint32_t m_ThreadCount;

   std::vector<std::unique_ptr<Worker>> m_Workers;

   std::mutex m_SharedMutex;
   std::deque<Job> m_SharedJobs;

   // Jobs queued and not yet taken, across every deque and the shared queue. A job is counted
   // before it is queued, so the count is never less than the jobs that can be taken, and a
   // thread that sees it at zero, under m_SleepMutex, may sleep without missing one.
   std::atomic<uint32_t> m_QueuedCount = 0;

   // What workers and waiting threads sleep on. Submitting a job wakes one thread; a group's last
   // job finishing wakes them all, as the waiter may be any of them.
   std::mutex m_SleepMutex;
   std::condition_variable_any m_WakeCondition;

   // JobGroups made on this pool and not yet destroyed (see "Shutdown" above).
   std::atomic<uint32_t> m_GroupCount = 0;

   // Last, so that the threads are stopped and joined before anything they use is destroyed.
   std::vector<std::jthread> m_Threads;
};


template<typename Function>
auto JobPool::Async(Function function) -> std::future<std::invoke_result_t<Function&>> {
   // A packaged_task keeps the function's result, or its exception, for the future.
   std::packaged_task<std::invoke_result_t<Function&>()> task(std::move(function));
   auto future = task.get_future();
   if (m_ThreadCount == 0) {
      task();
   } else {
      Submit(std::move(task));
   }
   return future;
}

}
