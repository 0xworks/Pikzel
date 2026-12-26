#include "Pikzel/Core/Log.h"

#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Filesystem.h"

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include <chrono>
#include <fstream>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace Pikzel::Log {

namespace {

// The logger objects are owned here. spdlog also keeps them in its own registry (so
// they can be looked up by name), which is why Shutdown() calls spdlog::shutdown() to
// release that second reference.
std::shared_ptr<spdlog::logger> s_CoreLogger;
std::shared_ptr<spdlog::logger> s_AppLogger;

// The log file, if there is one. Opened here, by path, rather than by spdlog's file sink, which
// takes the name as narrow text: on Windows that is the system's code page, which cannot name every
// folder (a user name in another script, say). The stream is written through an ostream sink.
std::ofstream s_LogFile;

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
      if (s_ActiveCapture != nullptr && message.level < spdlog::level::critical) {
         s_ActiveCapture->m_Messages.push_back({.logger = this, .level = message.level, .text = std::string(message.payload.begin(), message.payload.end())});
         return;
      }
      spdlog::logger::sink_it_(message);
   }
};


namespace {

// Opens the log file, keeping the last run's beside it. Returns why it could not, or nothing.
std::string
OpenLogFile(const std::filesystem::path& path) {
   std::error_code error;
   std::filesystem::create_directories(path.parent_path(), error);
   if (std::filesystem::exists(path, error)) {
      std::filesystem::path previous = path;
      previous.replace_filename(path.stem().native() + Filesystem::FromUtf8("-prev").native() + path.extension().native());
      // Fails if another run still has the file open; the new log is then not written either.
      std::filesystem::rename(path, previous, error);
   }
   // Binary, as spdlog ends lines itself (\r\n on Windows), which a text stream would end again.
   s_LogFile.open(path, std::ios::out | std::ios::trunc | std::ios::binary);
   if (!s_LogFile) {
      return error ? error.message() : std::string("the file could not be opened");
   }
   return {};
}

}


void
Init(const LogSettings& settings) {
   PKZL_CORE_ASSERT(!s_CoreLogger && !s_AppLogger, "Log::Init() called twice");

   // Both loggers write to the console through one shared sink, so that their
   // messages interleave in the order they were logged, and likewise to the file.
   spdlog::sink_ptr consoleSink;
   if (settings.isOnStandardError) {
      consoleSink = std::make_shared<spdlog::sinks::stderr_color_sink_mt>();
   } else {
      consoleSink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
   }
   consoleSink->set_pattern("%^[%T] %n: %v%$");
   std::vector<spdlog::sink_ptr> sinks{consoleSink};

   std::string fileError;
   if (!settings.file.empty()) {
      fileError = OpenLogFile(settings.file);
      if (fileError.empty()) {
         const auto fileSink = std::make_shared<spdlog::sinks::ostream_sink_mt>(s_LogFile);
         // With the date and the level spelled out, which the console shows by colour.
         fileSink->set_pattern("[%Y-%m-%d %T.%e] [%l] %n: %v");
         sinks.push_back(fileSink);
      }
   }

   s_CoreLogger = std::make_shared<CapturingLogger>("CORE", sinks.begin(), sinks.end());
   s_AppLogger = std::make_shared<CapturingLogger>("APP", sinks.begin(), sinks.end());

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
   // A log file is read after the fact, often after a crash, or after the program was ended from
   // outside, neither of which flushes. So with one, warnings are flushed at once too, and
   // everything else within a second, by spdlog's flusher thread. Flushing every message would
   // cost a write per message, which a script logging each frame would feel.
   if (s_LogFile.is_open()) {
      s_CoreLogger->flush_on(spdlog::level::warn);
      s_AppLogger->flush_on(spdlog::level::warn);
      spdlog::flush_every(std::chrono::seconds(1));
   }

   spdlog::register_logger(s_CoreLogger);
   spdlog::register_logger(s_AppLogger);

   PKZL_CORE_LOG_DEBUG("Logging initialised");
   if (!fileError.empty()) {
      PKZL_CORE_LOG_WARN("The log file '{}' could not be written, so the log goes to standard output only: {}", Filesystem::ToUtf8(settings.file), fileError);
   }
}


void
Shutdown() {
   if (s_CoreLogger) {
      PKZL_CORE_LOG_DEBUG("Logging shut down");
   }
   s_AppLogger.reset();
   s_CoreLogger.reset();
   spdlog::shutdown(); // flushes and drops every registered logger
   if (s_LogFile.is_open()) {
      s_LogFile.close();
   }
}


bool
IsInitialised() {
   return s_CoreLogger && s_AppLogger;
}


spdlog::logger&
GetCoreLogger() {
   PKZL_CORE_ASSERT(s_CoreLogger, "Log::Init() must be called before logging");
   return *s_CoreLogger;
}


spdlog::logger&
GetAppLogger() {
   PKZL_CORE_ASSERT(s_AppLogger, "Log::Init() must be called before logging");
   return *s_AppLogger;
}


Capture::Capture()
: m_Previous(s_ActiveCapture) {
   s_ActiveCapture = this;
}


Capture::~Capture() {
   PKZL_CORE_ASSERT(s_ActiveCapture == this, "Log captures must be destroyed in the reverse order they were made, on the thread that made them");
   s_ActiveCapture = m_Previous;
}


std::vector<CapturedMessage>
Capture::Take() {
   return std::exchange(m_Messages, {});
}


void
Replay(const std::vector<CapturedMessage>& messages) {
   for (const CapturedMessage& message : messages) {
      message.logger->log(message.level, "{}", message.text);
   }
}

}
