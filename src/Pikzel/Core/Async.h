#pragma once

#include "Pikzel/Core/JobPool.h"

#include <future>
#include <type_traits>
#include <utility>

namespace Pikzel {

// Runs function (callable with no arguments) on one of the pool's workers, and returns a
// std::future for what it returns, or what it throws. For background work whose result is
// collected later, such as a compile. A pool with no workers runs it straight away, on the calling
// thread.
template<typename Function>
auto
Async(JobPool& pool, Function function) {
   // A packaged_task keeps the function's result, or its exception, for the future.
   std::packaged_task<std::invoke_result_t<Function&>()> task(std::move(function));
   auto future = task.get_future();
   if (pool.GetThreadCount() == 0) {
      task();
   } else {
      pool.Submit(std::move(task));
   }
   return future;
}

}
