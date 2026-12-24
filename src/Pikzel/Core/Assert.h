#pragma once

#include <cstdint>
#include <format>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>

#if !defined(NDEBUG) && !defined(_MSC_VER)
   #include <csignal>
#endif

// Assertions: checks for programmer errors, made in debug builds only.
//
//    PKZL_CORE_ASSERT(index < m_Slots.size());
//    PKZL_CORE_ASSERT(index < m_Slots.size(), "There is no such slot");
//    PKZL_CORE_ASSERT(index < m_Slots.size(), "There is no slot {}, only {}", index, m_Slots.size());
//
// PKZL_CORE_ASSERT is for the engine and PKZL_ASSERT for code built on top of it, as for the logging
// macros (see Log.h). The message is optional, and is formatted, with std::format, only if the
// assertion fails.
//
// They are used rather than the standard assert because a failure goes to the engine's log, and so to
// the log file of a program with no console, and because a debugger stops on the line that failed
// rather than inside the C runtime. In a debugger the program can then be continued. Without one, the
// break ends it.
//
// With NDEBUG defined, as in release builds, nothing is evaluated: neither the condition nor the
// message may have side effects the program needs. The condition is still compiled, as an operand of
// sizeof, so that it cannot fall out of date, and so that a variable used only by an assertion does
// not cause an unused variable warning.
//
// An assertion is for a mistake in the code. A failure that a correct program can meet, such as a
// missing file or bad data in one, is an exception or an error to report instead.
#ifdef NDEBUG
   #define PKZL_CORE_ASSERT(condition, ...) static_cast<void>(sizeof(!(condition)))
   #define PKZL_ASSERT(condition, ...) static_cast<void>(sizeof(!(condition)))
#else
   #ifdef _MSC_VER
      #define PKZL_DEBUG_BREAK() __debugbreak()
   #else
      #define PKZL_DEBUG_BREAK() static_cast<void>(std::raise(SIGTRAP))
   #endif

   #define PKZL_CORE_ASSERT(condition, ...) PKZL_DETAIL_ASSERT(::Pikzel::Detail::AssertSource::Core, condition, __VA_ARGS__)
   #define PKZL_ASSERT(condition, ...) PKZL_DETAIL_ASSERT(::Pikzel::Detail::AssertSource::App, condition, __VA_ARGS__)

   // A do-while, so that it is one statement, which needs its semicolon and is safe in an if with no
   // braces. The break is here, rather than in ReportAssertFailure, for the debugger to stop on the
   // assertion itself.
   #define PKZL_DETAIL_ASSERT(source, condition, ...)                                                                                                      \
      do {                                                                                                                                                 \
         if (!(condition)) {                                                                                                                               \
            ::Pikzel::Detail::ReportAssertFailure(source, #condition, ::Pikzel::Detail::FormatAssertMessage(__VA_ARGS__), std::source_location::current()); \
            PKZL_DEBUG_BREAK();                                                                                                                            \
         }                                                                                                                                                 \
      } while (false)
#endif

namespace Pikzel::Detail {

// Which logger a failure goes to.
enum class AssertSource : uint8_t {
   Core,
   App,
};

// Logs a failed assertion as a fatal error, or writes it to standard error if there is no log, as
// before Log::Init().
void ReportAssertFailure(AssertSource source, std::string_view condition, std::string_view message, const std::source_location& location);

// An assertion with no message.
inline std::string
FormatAssertMessage() {
   return {};
}

template<typename... Args>
std::string
FormatAssertMessage(const std::format_string<Args...> format, Args&&... args) {
   return std::format(format, std::forward<Args>(args)...);
}

}
