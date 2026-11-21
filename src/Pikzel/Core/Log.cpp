#include "Pikzel/Core/Log.h"

#include <spdlog/sinks/stdout_color_sinks.h>

#include <cassert>
#include <memory>
#include <utility>

namespace Pikzel::Log {

namespace {

// The logger objects are owned here. spdlog also keeps them in its own registry (so
// they can be looked up by name), which is why Shutdown() calls spdlog::shutdown() to
// release that second reference.
std::shared_ptr<spdlog::logger> s_CoreLogger;
std::shared_ptr<spdlog::logger> s_AppLogger;

// The capture taking the calling thread's messages, if any. Thread-local by nature: a capture
// takes the messages of the thread that made it.
thread_local Capture* s_ActiveCapture = nullptr;

}


// A logger that hands messages to the calling thread's capture, when it has one, rather than to
// its sinks. Done in the logger rather than in a sink, so that every sink (the console, the
// editor's console panel, a test's) is held back alike.
class CapturingLogger final : public spdlog::logger {
public:
   using spdlog::logger::logger;

protected:
   void sink_it_(const spdlog::details::log_msg& message) override {
      if (s_ActiveCapture != nullptr) {
         s_ActiveCapture->m_Messages.push_back({.logger = this, .level = message.level, .text = std::string(message.payload.begin(), message.payload.end())});
         return;
      }
      spdlog::logger::sink_it_(message);
   }
};


void Init() {
   assert(!s_CoreLogger && !s_AppLogger && "Log::Init() called twice");

   // Both loggers write to standard output through one shared sink, so that their
   // messages interleave in the order they were logged.
   const auto consoleSink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
   consoleSink->set_pattern("%^[%T] %n: %v%$");

   s_CoreLogger = std::make_shared<CapturingLogger>("CORE", consoleSink);
   s_AppLogger = std::make_shared<CapturingLogger>("APP", consoleSink);

#ifdef NDEBUG
   const auto level = spdlog::level::info;
#else
   const auto level = spdlog::level::debug;
#endif
   s_CoreLogger->set_level(level);
   s_AppLogger->set_level(level);

   // Errors are flushed immediately so that they are not lost if the process then crashes.
   s_CoreLogger->flush_on(spdlog::level::err);
   s_AppLogger->flush_on(spdlog::level::err);

   spdlog::register_logger(s_CoreLogger);
   spdlog::register_logger(s_AppLogger);

   PKZL_CORE_LOG_DEBUG("Logging initialised");
}


void Shutdown() {
   if (s_CoreLogger) {
      PKZL_CORE_LOG_DEBUG("Logging shut down");
   }
   s_AppLogger.reset();
   s_CoreLogger.reset();
   spdlog::shutdown(); // flushes and drops every registered logger
}


spdlog::logger& GetCoreLogger() {
   assert(s_CoreLogger && "Log::Init() must be called before logging");
   return *s_CoreLogger;
}


spdlog::logger& GetAppLogger() {
   assert(s_AppLogger && "Log::Init() must be called before logging");
   return *s_AppLogger;
}


Capture::Capture()
: m_Previous(s_ActiveCapture) {
   s_ActiveCapture = this;
}


Capture::~Capture() {
   assert(s_ActiveCapture == this && "Log captures must be destroyed in the reverse order they were made, on the thread that made them");
   s_ActiveCapture = m_Previous;
}


std::vector<CapturedMessage> Capture::Take() {
   return std::exchange(m_Messages, {});
}


void Replay(const std::vector<CapturedMessage>& messages) {
   for (const CapturedMessage& message : messages) {
      message.logger->log(message.level, "{}", message.text);
   }
}

}
