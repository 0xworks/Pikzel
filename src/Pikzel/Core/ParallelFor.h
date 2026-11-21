#pragma once

#include "Pikzel/Core/JobGroup.h"
#include "Pikzel/Core/JobPool.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <exception>
#include <mutex>

namespace Pikzel {

// Calls body(begin, end) on ranges of indices that together cover [0, count) once each, on the
// pool's workers and the calling thread, and returns when every range is done.
//
// Ranges are grainSize indices long, but for the last. The body gets ranges rather than single
// indices so that what it sets up for its work (scratch buffers, say) is set up once per range
// rather than once per item; a grain size of a few items, or more for cheap ones, keeps the cost
// of handing out ranges small next to the work.
//
// Ranges are handed out dynamically. Rather than a job per range, one job is started for each
// worker that can help (no more than there are ranges, less the one the calling thread runs), and
// each, along with the calling thread, claims the next range from a shared counter until none are
// left. A thread whose ranges turn out cheap simply claims more, so uneven work balances itself,
// and the number of jobs stays small however large count is. Box3D's own parallel-for works the
// same way.
//
// Which thread runs which range varies from run to run. Results do not, as long as the body
// writes only to the items in its range: anything combined across items should be combined
// afterwards, in index order.
//
// If the body throws, the first exception is rethrown once every range has been run; the other
// ranges still run.
template<typename Body>
void
ParallelFor(JobPool& pool, const std::size_t count, const std::size_t grainSize, Body&& body) {
   if (count == 0) {
      return;
   }
   const std::size_t rangeSize = std::max<std::size_t>(grainSize, 1);
   const std::size_t rangeCount = (count + rangeSize - 1) / rangeSize;
   std::atomic<std::size_t> nextRange = 0;
   // Caught for each range, so that a thread whose range threw goes on to claim the next.
   std::mutex exceptionMutex;
   std::exception_ptr exception;
   const auto runRanges = [&] {
      for (std::size_t range = nextRange.fetch_add(1, std::memory_order_relaxed); range < rangeCount; range = nextRange.fetch_add(1, std::memory_order_relaxed)) {
         const std::size_t begin = range * rangeSize;
         try {
            body(begin, std::min(begin + rangeSize, count));
         } catch (...) {
            const std::lock_guard lock(exceptionMutex);
            if (!exception) {
               exception = std::current_exception();
            }
         }
      }
   };

   JobGroup group(pool);
   const std::size_t helperCount = std::min<std::size_t>(pool.GetConcurrency() - 1, rangeCount - 1);
   for (std::size_t i = 0; i < helperCount; ++i) {
      group.Run(runRanges);
   }
   runRanges();
   group.Wait();
   if (exception) {
      std::rethrow_exception(exception);
   }
}

}
