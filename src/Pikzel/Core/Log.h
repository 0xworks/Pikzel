#pragma once

#include <spdlog/spdlog.h>

#include <filesystem>
#include <string>
#include <vector>

// Engine logging, built on spdlog.
//
// There are two loggers: "CORE" for messages from the engine itself and "APP" for
// messages from code built on top of the engine (games, examples, the editor).
// Keeping them separate makes it easy to see where a message came from, and lets each
// be filtered independently.
//
// Logging is one of the few deliberately process-wide services in the engine. Almost
// every subsystem needs it, and threading a logger reference through every constructor
// would add noise without adding clarity. The loggers are created once by Log::Init()
// and destroyed by Log::Shutdown(); everything else in the engine avoids global state.
//
// spdlog's "_mt" loggers are used, so logging from multiple threads is safe once Init()
// has returned. Init() and Shutdown() themselves must be called from the main thread
// while no other threads are logging.
namespace Pikzel::Log {

struct LogSettings {
   // A file to write the log to as well as standard output, for a program that may have no console
   // to show it, such as a game's player. Empty for none. Its folder is created if need be. The file
   // the last run wrote, if there is one, is kept beside it as <name>-prev<extension> (Player.log
   // becomes Player-prev.log), so that a run that went wrong can still be read after the program
   // has been started again.
   std::filesystem::path file;
   // Whether the console log goes to standard error rather than standard output, for a command-line
   // tool whose standard output is its result, to be read by another program.
   bool isOnStandardError = false;
};

// Creates the loggers. Must be called before any logging macro is used. A log file that cannot be
// written does not fail it: the program logs to standard output alone, and says so.
void Init(const LogSettings& settings = {});

// Flushes and destroys the loggers. Logging after this point is a programmer error.
void Shutdown();

// Whether Init() has been called, and Shutdown() has not been since.
bool IsInitialised();

spdlog::logger& GetCoreLogger();
spdlog::logger& GetAppLogger();

// A message held back by a Capture, to be logged later.
struct CapturedMessage {
   spdlog::logger* logger = nullptr;
   spdlog::level::level_enum level = spdlog::level::info;
   std::string text;
};

// Holds back the messages logged on the calling thread while it exists, rather than letting them
// reach the sinks, so that they can be logged later with Replay.
//
// For work that runs in parallel but whose messages should come out in a fixed order, as if it
// had run one piece after another: each piece captures its messages, and once all are done the
// messages are replayed piece by piece (see AssetDatabase::CompileStale). Only messages logged at
// a level the logger lets through are captured, and fatal ones never are: the program is likely to end
// before they could be replayed.
//
// Captures nest: a capture made while another is active on the same thread takes the messages
// until it is destroyed, and then the outer one takes them again. That matters on a thread that
// waits for jobs, which may run another piece of work, with its own capture, in the middle of
// its own.
class Capture {
public:
   Capture();
   ~Capture();

   // The capture is found through a thread-local pointer to it, so it stays where it is.
   Capture(const Capture&) = delete;
   Capture& operator=(const Capture&) = delete;
   Capture(Capture&&) = delete;
   Capture& operator=(Capture&&) = delete;

   // The messages captured so far, in the order they were logged. The capture is left empty, and
   // goes on capturing.
   std::vector<CapturedMessage> Take();

private:
   friend class CapturingLogger;

   Capture* m_Previous = nullptr;
   std::vector<CapturedMessage> m_Messages;
};

// Logs messages a Capture held back, in order, through the loggers they were logged with.
void Replay(const std::vector<CapturedMessage>& messages);

}

// Macros (rather than functions) so that logging can later be compiled out of particular
// build configurations without touching call sites. Arguments use std::format syntax:
//    PKZL_LOG_INFO("Loaded {} meshes in {:.2f} ms", meshCount, milliseconds);

#define PKZL_CORE_LOG_TRACE(...) ::Pikzel::Log::GetCoreLogger().trace(__VA_ARGS__)
#define PKZL_CORE_LOG_DEBUG(...) ::Pikzel::Log::GetCoreLogger().debug(__VA_ARGS__)
#define PKZL_CORE_LOG_INFO(...)  ::Pikzel::Log::GetCoreLogger().info(__VA_ARGS__)
#define PKZL_CORE_LOG_WARN(...)  ::Pikzel::Log::GetCoreLogger().warn(__VA_ARGS__)
#define PKZL_CORE_LOG_ERROR(...) ::Pikzel::Log::GetCoreLogger().error(__VA_ARGS__)
#define PKZL_CORE_LOG_FATAL(...) ::Pikzel::Log::GetCoreLogger().critical(__VA_ARGS__)

#define PKZL_LOG_TRACE(...) ::Pikzel::Log::GetAppLogger().trace(__VA_ARGS__)
#define PKZL_LOG_DEBUG(...) ::Pikzel::Log::GetAppLogger().debug(__VA_ARGS__)
#define PKZL_LOG_INFO(...)  ::Pikzel::Log::GetAppLogger().info(__VA_ARGS__)
#define PKZL_LOG_WARN(...)  ::Pikzel::Log::GetAppLogger().warn(__VA_ARGS__)
#define PKZL_LOG_ERROR(...) ::Pikzel::Log::GetAppLogger().error(__VA_ARGS__)
#define PKZL_LOG_FATAL(...) ::Pikzel::Log::GetAppLogger().critical(__VA_ARGS__)
