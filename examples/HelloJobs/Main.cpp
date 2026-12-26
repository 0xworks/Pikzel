// HelloJobs: a tour of the job system (see docs/JobSystem.md), in a console program with no
// window or GPU.
//
//  1. ParallelFor: rendering a Mandelbrot set, a row per item, on pools of different sizes, to
//     show how the work scales and that the result does not depend on the pool.
//  2. JobGroup: a merge sort that forks a job for one half and sorts the other itself. The jobs
//     wait for jobs they started, which works even with a single worker, because a thread that
//     waits runs queued jobs while it does.
//  3. Two pools: a long computation on a background pool with Async, while "frames" go on using
//     the frame pool, polling for the result between them.
//  4. Exceptions: a job's exception reaches the thread that waits for it.
//
// Run a release build for meaningful timings. In a profiling build (PKZL_ENABLE_PROFILING), Tracy
// shows each worker thread and the zones below on whichever thread ran them.

#include "Pikzel/Core/Async.h"
#include "Pikzel/Core/JobGroup.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/ParallelFor.h"
#include "Pikzel/Core/Profiler.h"

#include <algorithm>
#include <chrono>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <future>
#include <numeric>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace pk = Pikzel;

namespace {

using Clock = std::chrono::steady_clock;


double
MillisecondsSince(const Clock::time_point start) {
   return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}


// The Mandelbrot set: each pixel counts how many iterations of z = z² + c it takes for z to
// escape, where c is the pixel's position. Points inside the set never escape, so rows that
// cross it cost far more than rows that do not: uneven work, which ParallelFor's dynamic
// ranges balance.
struct Image {
   uint32_t width = 0;
   uint32_t height = 0;
   std::vector<uint16_t> iterations;
};


uint16_t
Escape(const std::complex<double> c, const uint16_t maxIterations) {
   std::complex<double> z = 0.0;
   for (uint16_t i = 0; i < maxIterations; ++i) {
      z = z * z + c;
      if (std::norm(z) > 4.0) {
         return i;
      }
   }
   return maxIterations;
}


void
RenderRows(Image& image, const uint16_t maxIterations, const std::size_t beginRow, const std::size_t endRow) {
   for (std::size_t y = beginRow; y < endRow; ++y) {
      const double imaginary = 1.2 - 2.4 * static_cast<double>(y) / image.height;
      for (uint32_t x = 0; x < image.width; ++x) {
         const double real = -2.2 + 3.2 * static_cast<double>(x) / image.width;
         image.iterations[y * image.width + x] = Escape({real, imaginary}, maxIterations);
      }
   }
}


// Each range writes only its own rows, so the image is the same whichever thread renders which
// row, and however many there are.
void
RenderMandelbrot(pk::JobPool& pool, Image& image, const uint16_t maxIterations) {
   PKZL_PROFILE_FUNCTION();
   image.iterations.resize(std::size_t{image.width} * image.height);
   pk::ParallelFor(pool, image.height, 4, [&](const std::size_t begin, const std::size_t end) {
      PKZL_PROFILE_SCOPE("Render rows");
      RenderRows(image, maxIterations, begin, end);
   });
}


uint64_t
Checksum(const Image& image) {
   return std::accumulate(image.iterations.begin(), image.iterations.end(), uint64_t{0}, [](const uint64_t sum, const uint16_t value) {
      return sum * 31 + value;
   });
}


void
PrintImage(const Image& image, const uint16_t maxIterations) {
   static constexpr std::string_view shades = " .:-=+*#%@";
   for (uint32_t y = 0; y < image.height; ++y) {
      std::string line;
      for (uint32_t x = 0; x < image.width; ++x) {
         const uint16_t value = image.iterations[y * image.width + x];
         line += value == maxIterations ? '@' : shades[value * (shades.size() - 1) / maxIterations];
      }
      PKZL_LOG_INFO("   {}", line);
   }
}


void
DemoParallelFor() {
   PKZL_LOG_INFO("1. ParallelFor: a 1600x1000 Mandelbrot set, a row per item");

   const uint16_t maxIterations = 500;
   std::vector<uint32_t> threadCounts = {0, 1, 3, 7, 15};
   const uint32_t frameThreadCount = pk::JobPool::GetFrameThreadCount();
   std::erase_if(threadCounts, [&](const uint32_t count) {
      return count >= frameThreadCount;
   });
   threadCounts.push_back(frameThreadCount);

   double singleThreadTime = 0.0;
   uint64_t singleThreadChecksum = 0;
   for (const uint32_t threadCount : threadCounts) {
      pk::JobPool pool({.name = "Frame worker", .threadCount = threadCount});
      Image image{.width = 1600, .height = 1000};

      // The best of three runs, as the first may pay for page faults and the caches warming up.
      double bestTime = 0.0;
      for (int run = 0; run < 3; ++run) {
         const auto start = Clock::now();
         RenderMandelbrot(pool, image, maxIterations);
         const double time = MillisecondsSince(start);
         bestTime = run == 0 ? time : std::min(bestTime, time);
      }

      const uint64_t checksum = Checksum(image);
      if (threadCount == 0) {
         singleThreadTime = bestTime;
         singleThreadChecksum = checksum;
      }
      PKZL_LOG_INFO("   {:2} workers + the waiting thread: {:7.1f} ms, {:4.1f}x faster, image {}", threadCount, bestTime, singleThreadTime / bestTime, checksum == singleThreadChecksum ? "identical" : "DIFFERENT");
   }

   pk::JobPool pool({.name = "Frame worker", .threadCount = frameThreadCount});
   Image preview{.width = 72, .height = 24};
   RenderMandelbrot(pool, preview, 64);
   PrintImage(preview, 64);
}


// Sorts the first half in a job and the second on this thread, then merges them. Each half
// does the same, so the jobs form a tree, and every level waits for the jobs it started. A
// thread waiting in Wait runs queued jobs, often its own child, so no thread sits idle and
// nothing deadlocks however few workers there are.
void
ParallelMergeSort(pk::JobPool& pool, const std::span<int> values) {
   // Below this, a job costs more than it saves.
   constexpr std::size_t serialSize = 16 * 1024;
   if (values.size() <= serialSize) {
      std::sort(values.begin(), values.end());
      return;
   }
   const std::span<int> left = values.first(values.size() / 2);
   const std::span<int> right = values.subspan(values.size() / 2);

   pk::JobGroup group(pool);
   group.Run([&pool, left] {
      ParallelMergeSort(pool, left);
   });
   ParallelMergeSort(pool, right);
   group.Wait();

   PKZL_PROFILE_SCOPE("Merge");
   std::inplace_merge(values.begin(), values.begin() + left.size(), values.end());
}


void
DemoJobGroup() {
   PKZL_LOG_INFO("");
   PKZL_LOG_INFO("2. JobGroup: merge sorting 8 million integers, as a tree of jobs that wait for their children");

   std::vector<int> unsorted(8 * 1024 * 1024);
   std::mt19937 random(1234);
   std::ranges::generate(unsorted, [&] {
      return static_cast<int>(random());
   });

   std::vector<int> values = unsorted;
   auto start = Clock::now();
   std::sort(values.begin(), values.end());
   const double sortTime = MillisecondsSince(start);
   PKZL_LOG_INFO("   std::sort on one thread:            {:7.1f} ms", sortTime);

   for (const uint32_t threadCount : {1u, pk::JobPool::GetFrameThreadCount()}) {
      pk::JobPool pool({.name = "Frame worker", .threadCount = threadCount});
      values = unsorted;
      start = Clock::now();
      ParallelMergeSort(pool, values);
      const double time = MillisecondsSince(start);
      PKZL_LOG_INFO("   merge sort, {:2} workers + the waiter: {:7.1f} ms, {:4.1f}x faster, {}", threadCount, time, sortTime / time, std::ranges::is_sorted(values) ? "sorted" : "NOT SORTED");
   }
   PKZL_LOG_INFO("   (The final merges run on one thread each, which limits the gain.)");
}


// Counts the primes below limit, slowly: a stand-in for background work such as compiling.
uint32_t
CountPrimes(const uint32_t limit) {
   PKZL_PROFILE_FUNCTION();
   uint32_t count = 0;
   for (uint32_t n = 2; n < limit; ++n) {
      bool isPrime = true;
      for (uint32_t divisor = 2; divisor * divisor <= n; ++divisor) {
         if (n % divisor == 0) {
            isPrime = false;
            break;
         }
      }
      count += isPrime ? 1 : 0;
   }
   return count;
}


void
DemoTwoPools() {
   PKZL_LOG_INFO("");
   PKZL_LOG_INFO("3. Two pools: counting primes on the background pool while frames run on the frame pool");

   // The order matters: a pool must outlive the work on it. The future is declared after the
   // pools, so it goes first.
   pk::JobPool framePool({.name = "Frame worker", .threadCount = pk::JobPool::GetFrameThreadCount()});
   pk::JobPool backgroundPool({.name = "Background worker", .threadCount = 1});

   const auto start = Clock::now();
   std::future<uint32_t> primes = pk::Async(backgroundPool, [] {
      return CountPrimes(4'000'000);
   });

   // A frame's work is waited for within the frame; the background result is only polled for.
   // A frame never helps with the background work, as the pools share no jobs.
   uint32_t frameCount = 0;
   double longestFrame = 0.0;
   Image frame{.width = 320, .height = 200};
   while (primes.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
      PKZL_PROFILE_FRAME();
      const auto frameStart = Clock::now();
      RenderMandelbrot(framePool, frame, 200);
      longestFrame = std::max(longestFrame, MillisecondsSince(frameStart));
      ++frameCount;
   }
   PKZL_LOG_INFO("   {} primes below 4,000,000, found in {:.0f} ms in the background", primes.get(), MillisecondsSince(start));
   PKZL_LOG_INFO("   meanwhile, {} frames ran on the frame pool, the longest taking {:.2f} ms", frameCount, longestFrame);
}


void
DemoExceptions() {
   PKZL_LOG_INFO("");
   PKZL_LOG_INFO("4. Exceptions: a job that throws");

   pk::JobPool pool({.name = "Frame worker", .threadCount = 3});

   // The group's other jobs still run; Wait rethrows the first exception once all are done.
   // A char per job rather than a vector<bool>, whose elements share bytes, so that jobs writing
   // neighbouring elements would race.
   std::vector<char> isFinished(8, 0);
   pk::JobGroup group(pool);
   for (int i = 0; i < 8; ++i) {
      group.Run([&isFinished, i] {
         if (i == 5) {
            throw std::runtime_error(std::format("job {} failed", i));
         }
         isFinished[i] = 1;
      });
   }
   try {
      group.Wait();
   } catch (const std::exception& e) {
      PKZL_LOG_INFO("   JobGroup::Wait rethrew '{}', after the other {} jobs finished", e.what(), std::ranges::count(isFinished, 1));
   }

   // Async keeps the exception in its future, which rethrows it from get.
   std::future<int> future = pk::Async(pool, []() -> int {
      throw std::runtime_error("no result");
   });
   try {
      future.get();
   } catch (const std::exception& e) {
      PKZL_LOG_INFO("   std::future::get rethrew '{}'", e.what());
   }
}

}


int
main() {
   pk::Log::Init();
   PKZL_LOG_INFO("This machine has {} hardware threads, so a frame pool has {} workers", std::thread::hardware_concurrency(), pk::JobPool::GetFrameThreadCount());
   PKZL_LOG_INFO("");

   DemoParallelFor();
   DemoJobGroup();
   DemoTwoPools();
   DemoExceptions();

   pk::Log::Shutdown();
   return 0;
}
