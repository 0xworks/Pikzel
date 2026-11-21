#include "Pikzel/Core/JobGroup.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"

#include <utility>

namespace Pikzel {

JobGroup::JobGroup(JobPool& pool)
: m_Pool(pool) {
   m_Pool.m_GroupCount.fetch_add(1);
}


JobGroup::~JobGroup() {
   WaitForJobs();
   if (m_Exception) {
      try {
         std::rethrow_exception(m_Exception);
      } catch (const std::exception& e) {
         PKZL_CORE_LOG_ERROR("A job threw an exception that nothing waited for: {}", e.what());
      } catch (...) {
         PKZL_CORE_LOG_ERROR("A job threw an exception that nothing waited for");
      }
   }
   m_Pool.m_GroupCount.fetch_sub(1);
}


void JobGroup::Run(Job job) {
   m_PendingCount.fetch_add(1, std::memory_order_relaxed);
   m_Pool.Submit([this, job = std::move(job)]() mutable {
      try {
         job();
      } catch (...) {
         const std::lock_guard lock(m_ExceptionMutex);
         if (!m_Exception) {
            m_Exception = std::current_exception();
         }
      }
      // Once the count reaches zero the waiter may return and destroy the group at any moment, so
      // nothing of the group is touched after the decrement: the pool, which outlives it, is
      // fetched first.
      JobPool& pool = m_Pool;
      if (m_PendingCount.fetch_sub(1, std::memory_order_acq_rel) == 1) {
         pool.WakeWaiters();
      }
   });
}


void JobGroup::Wait() {
   WaitForJobs();
   // Taken out of the group, so that it is rethrown once, and the group can be used again.
   std::exception_ptr exception;
   {
      const std::lock_guard lock(m_ExceptionMutex);
      exception = std::exchange(m_Exception, nullptr);
   }
   if (exception) {
      std::rethrow_exception(exception);
   }
}


bool JobGroup::IsDone() const {
   return m_PendingCount.load(std::memory_order_acquire) == 0;
}


void JobGroup::WaitForJobs() {
   if (IsDone()) {
      return;
   }
   PKZL_PROFILE_SCOPE("Wait for jobs");
   while (!IsDone()) {
      if (m_Pool.TryRunJob()) {
         continue;
      }
      // Nothing to take: the group's last jobs are running on other threads. Sleep until one of
      // them finishes the group, or until a job is queued, which may be one they started.
      m_Pool.SleepUntil([this] {
         return IsDone();
      });
   }
}

}
