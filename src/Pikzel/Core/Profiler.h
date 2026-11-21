#pragma once

// CPU profiling macros, for the Tracy profiler (see docs/Profiling.md).
//
// Instrumented code marks out zones, timed regions of a thread's work, and Tracy shows them on
// a timeline, nested as they were called, frame by frame. Zones are placed at the level where a
// frame's time is spent and decided: the world's update and its steps, the scene renderer's
// passes, asset loading and compiling. Not every function: a zone costs a few nanoseconds, which
// is nothing for a pass that takes a millisecond and a lot for a function called a million times
// a frame.
//
// These are macros, rather than a thin profiler class, for two reasons. Built without
// PKZL_ENABLE_PROFILING (the default), they expand to nothing: no Tracy header is included, no
// argument is evaluated and nothing is linked, so instrumentation can stay in the code for
// good. And a zone needs a static description of where it is (its name, function, file and
// line), which only a macro at the call site can make without cost at run time.
//
// The macros map one to one onto Tracy's, which are documented in Tracy's manual. Only the ones
// the engine uses are wrapped; more can be added the same way when there is a use for them. GPU
// zones are separate, in Renderer/GpuProfiler.h, as they need a command list.
//
//    void AnimationSystem::Update(...) {
//       PKZL_PROFILE_FUNCTION();
//       ...
//       {
//          PKZL_PROFILE_SCOPE("Root motion");
//          ...
//       }
//    }
//
// A scope can hold one zone macro. For several in a row, give each its own block.

#if defined(PKZL_ENABLE_PROFILING)

   #include <tracy/Tracy.hpp>

   #include <format>
   #include <string>

   // Ends a frame. Called once per frame, by whatever owns the main loop, so that Tracy can group
   // zones by frame and show frame times.
   #define PKZL_PROFILE_FRAME() FrameMark

   // A zone from here to the end of the enclosing scope, named by a string literal.
   #define PKZL_PROFILE_SCOPE(name) ZoneScopedN(name)

   // A zone from here to the end of the enclosing scope, named after the enclosing function.
   #define PKZL_PROFILE_FUNCTION() ZoneScoped

   // Attaches text to the zone in this scope, shown when the zone is inspected, such as the name
   // of the asset a load zone loaded. The arguments are those of std::format. The text is only
   // formatted while a profiler is recording the zone.
   #define PKZL_PROFILE_ZONE_TEXT(...)                                  \
   do {                                                              \
      if (ZoneIsActive) {                                            \
         const std::string pkzlZoneText = std::format(__VA_ARGS__); \
         ZoneText(pkzlZoneText.data(), pkzlZoneText.size());         \
      }                                                              \
   } while (false)

   // Names the calling thread in the profiler. name is copied.
   #define PKZL_PROFILE_THREAD_NAME(name) ::tracy::SetThreadName(name)

   // Adds a point to a plot, a graph of a value over time shown alongside the timeline. name must
   // be a string literal, as Tracy tells plots apart by its address.
   #define PKZL_PROFILE_PLOT(name, value) TracyPlot(name, value)

#else

   #define PKZL_PROFILE_FRAME() static_cast<void>(0)
   #define PKZL_PROFILE_SCOPE(name) static_cast<void>(0)
   #define PKZL_PROFILE_FUNCTION() static_cast<void>(0)
   #define PKZL_PROFILE_ZONE_TEXT(...) static_cast<void>(0)
   #define PKZL_PROFILE_THREAD_NAME(name) static_cast<void>(0)
   #define PKZL_PROFILE_PLOT(name, value) static_cast<void>(0)

#endif
