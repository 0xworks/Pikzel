#pragma once

#include "Pikzel/Core/JobPool.h"

#include <atomic>
#include <cstdint>
#include <exception>
#include <mutex>

namespace Pikzel {

// Jobs that are waited for together: a count of the jobs not yet finished, and the first
// exception any of them threw. Counting jobs and waiting for the count to reach zero is how jobs
// depend on each other here: a fork/join, which is the shape of all the engine's parallel work.
//
//    JobGroup group(pool);
//    for (Chunk& chunk : chunks) {
//       group.Run([&chunk] { Process(chunk); });
//    }
//    group.Wait();
//
// Waiting helps
// -------------
// Wait does not just sleep. While the group's jobs are unfinished, the waiting thread takes jobs
// queued on the pool and runs them itself, sleeping only when there is nothing left to take and
// the group's last jobs are running on other threads. So the waiting thread is never idle while
// there is work, and a job that waits for jobs it started cannot deadlock the pool, however few
// workers there are: if no one else runs them, it does. That also means a waiting thread may run
// jobs from other groups on the same pool before returning, which is why long or blocking work
// belongs in a pool of its own.
//
// Rules for jobs
// --------------
// Breaking these deadlocks or races rather than failing cleanly:
//
//  - No blocking in frame jobs: no file I/O, no AssetHandle::Wait, no std::future::get, no locks
//    held for long. Work that blocks belongs in a background pool.
//  - No spinning until another job does something. The thread spinning may be the one that would
//    have run that job, which then sits under the spinner, on the same stack, never to finish.
//  - Nothing that must run on the main thread: managed scripts, GLFW, ImGui, GPU submission.
//  - No structural changes to a scene (entities created or destroyed, components added or
//    removed) while jobs read it. A job writes only to the items it was given.
//
// Lifetime
// --------
// The destructor waits for the group's jobs, as std::jthread's destructor joins its thread, so
// jobs may capture the locals of the function that started them by reference: the function cannot
// return, or unwind, before its jobs finish.
//
// Memory ordering
// ---------------
// A job finishing decrements the count with release ordering, and Wait reads it with acquire
// ordering, so everything a job wrote is visible to the thread whose Wait returned.
class JobGroup {
public:
   // The pool must outlive the group.
   explicit JobGroup(JobPool& pool);

   // Waits for the group's jobs. An exception that Wait has not rethrown is logged, not thrown.
   ~JobGroup();

   // Jobs refer to the group, so it stays where it is.
   JobGroup(const JobGroup&) = delete;
   JobGroup& operator=(const JobGroup&) = delete;
   JobGroup(JobGroup&&) = delete;
   JobGroup& operator=(JobGroup&&) = delete;

   // Queues job on the pool, as part of this group.
   void Run(Job job);

   // Returns once every job run in the group so far has finished, running the pool's queued jobs
   // in the meantime (see "Waiting helps" above). If any job threw, rethrows the first exception;
   // the group's other jobs still ran to the end. The group can be used again afterwards.
   void Wait();

   bool IsDone() const;

private:
   // Waits without rethrowing.
   void WaitForJobs();

   JobPool& m_Pool;
   std::atomic<uint32_t> m_PendingCount = 0;
   std::mutex m_ExceptionMutex;
   std::exception_ptr m_Exception;
};

}
