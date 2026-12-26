#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Profiler.h"

#include <algorithm>
#include <format>
#include <utility>

namespace Pikzel {

namespace {

// Which pool's worker the calling thread is, and which worker, so that a job submitted by a worker
// goes on that worker's own deque. Null on threads that are not workers. Thread-local by nature:
// it says who the thread is, and holds no engine state.
thread_local const JobPool* s_WorkerPool = nullptr;
thread_local uint32_t s_WorkerIndex = 0;

}


JobPool::JobPool(const JobPoolSettings& settings)
: m_Name(settings.name)
, m_ThreadCount(settings.threadCount) {
   m_Workers.reserve(settings.threadCount);
   for (uint32_t i = 0; i < settings.threadCount; ++i) {
      m_Workers.push_back(std::make_unique<Worker>());
   }
   // Started once every deque exists, as a worker may steal from any of them.
   m_Threads.reserve(settings.threadCount);
   for (uint32_t i = 0; i < settings.threadCount; ++i) {
      m_Threads.emplace_back([this, i](const std::stop_token stopToken) {
         RunWorker(stopToken, i);
      });
   }
}


JobPool::~JobPool() {
   PKZL_CORE_ASSERT(m_GroupCount.load() == 0, "A JobGroup outlived its JobPool: make the pool before anything that runs jobs on it");
   // Every worker is told to stop before any is joined, so that they stop together rather than
   // one after another. The condition variable's wait returns when a stop is requested.
   for (std::jthread& thread : m_Threads) {
      thread.request_stop();
   }
   m_Threads.clear();
   // The jobs still queued are destroyed with the deques.
}


uint32_t
JobPool::GetFrameThreadCount() {
   // hardware_concurrency says 0 when it does not know.
   return std::max(std::thread::hardware_concurrency(), 1u) - 1;
}


uint32_t
JobPool::GetThreadCount() const {
   return m_ThreadCount;
}


uint32_t
JobPool::GetConcurrency() const {
   return GetThreadCount() + 1;
}


void
JobPool::Submit(Job job) {
   // Counted first (see m_QueuedCount).
   m_QueuedCount.fetch_add(1);
   if (s_WorkerPool == this) {
      Worker& worker = *m_Workers[s_WorkerIndex];
      const std::lock_guard lock(worker.mutex);
      worker.jobs.push_back(std::move(job));
   } else {
      const std::lock_guard lock(m_SharedMutex);
      m_SharedJobs.push_back(std::move(job));
   }
   // Taking the sleep mutex, however briefly, means a thread that has just seen no jobs queued is
   // either already asleep, and woken by the notify, or has not yet checked, and will see this
   // one. Without it, the notify could fall between the check and the sleep and be lost. Counting
   // sleepers would let most submissions skip the lock; at the engine's job counts it is not
   // worth the extra reasoning.
   {
      const std::lock_guard lock(m_SleepMutex);
   }
   m_WakeCondition.notify_one();
}


bool
JobPool::TryTakeJob(Job& job) {
   const bool isWorker = s_WorkerPool == this;
   if (isWorker) {
      Worker& worker = *m_Workers[s_WorkerIndex];
      const std::lock_guard lock(worker.mutex);
      if (!worker.jobs.empty()) {
         job = std::move(worker.jobs.back());
         worker.jobs.pop_back();
         m_QueuedCount.fetch_sub(1);
         return true;
      }
   }
   {
      const std::lock_guard lock(m_SharedMutex);
      if (!m_SharedJobs.empty()) {
         job = std::move(m_SharedJobs.front());
         m_SharedJobs.pop_front();
         m_QueuedCount.fetch_sub(1);
         return true;
      }
   }
   // Steal, starting from the next worker along, so that thieves spread across the deques rather
   // than all trying the first.
   const std::size_t workerCount = m_Workers.size();
   const std::size_t start = isWorker ? s_WorkerIndex + 1 : 0;
   for (std::size_t i = 0; i < workerCount; ++i) {
      Worker& victim = *m_Workers[(start + i) % workerCount];
      const std::lock_guard lock(victim.mutex);
      if (!victim.jobs.empty()) {
         job = std::move(victim.jobs.front());
         victim.jobs.pop_front();
         m_QueuedCount.fetch_sub(1);
         return true;
      }
   }
   return false;
}


bool
JobPool::TryRunJob() {
   Job job;
   if (!TryTakeJob(job)) {
      return false;
   }
   job();
   return true;
}


void
JobPool::SleepUntil(const std::function<bool()>& isDone) {
   std::unique_lock lock(m_SleepMutex);
   m_WakeCondition.wait(lock, [&] {
      return m_QueuedCount.load() > 0 || isDone();
   });
}


void
JobPool::WakeWaiters() {
   // The lock is taken for the same reason as in Submit.
   {
      const std::lock_guard lock(m_SleepMutex);
   }
   m_WakeCondition.notify_all();
}


void
JobPool::RunWorker(const std::stop_token stopToken, const uint32_t index) {
   s_WorkerPool = this;
   s_WorkerIndex = index;
   PKZL_PROFILE_THREAD_NAME(std::format("{} {}", m_Name, index + 1).c_str());

   while (!stopToken.stop_requested()) {
      if (TryRunJob()) {
         continue;
      }
      std::unique_lock lock(m_SleepMutex);
      m_WakeCondition.wait(lock, stopToken, [&] {
         return m_QueuedCount.load() > 0;
      });
   }
}

}
