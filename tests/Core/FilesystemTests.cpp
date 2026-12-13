#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"

#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace pk = Pikzel;

namespace {

std::string
ReadText(const std::filesystem::path& path) {
   const std::vector<std::byte> data = pk::Filesystem::ReadBinaryFile(path);
   return std::string(reinterpret_cast<const char*>(data.data()), data.size());
}

}


TEST_CASE("The executable's path is found, and its directory is the one it is in", "[core][filesystem]") {
   const std::filesystem::path executable = pk::Filesystem::GetExecutablePath();
   CHECK(executable.is_absolute());
   CHECK(std::filesystem::is_regular_file(executable));
   CHECK(pk::Filesystem::GetExecutableDirectory() == executable.parent_path());
}


TEST_CASE("The user's data directory is an existing directory", "[core][filesystem]") {
   const std::filesystem::path directory = pk::Filesystem::GetUserDataDirectory();
   CHECK(directory.is_absolute());
   CHECK(std::filesystem::is_directory(directory));
}


// Logging is process-wide, so this stops the test run's logging, starts its own twice, and starts
// the run's again, as LogListener.cpp does.
TEST_CASE("The log is written to a file, and the last run's is kept beside it", "[core][log]") {
   const TemporaryDirectory directory("LogFile");
   const std::filesystem::path file = directory.GetPath() / "Logs" / "Player.log";

   pk::Log::Shutdown();
   pk::Log::Init({.file = file});
   PKZL_LOG_INFO("first run");
   pk::Log::Shutdown();
   pk::Log::Init({.file = file});
   PKZL_LOG_INFO("second run");
   pk::Log::Shutdown();
   pk::Log::Init();

   // The folder is made, the file holds this run's log alone, and the last run's is kept.
   const std::string current = ReadText(file);
   CHECK(current.find("second run") != std::string::npos);
   CHECK(current.find("first run") == std::string::npos);
   CHECK(current.find("[info] APP: second run") != std::string::npos);
   const std::string previous = ReadText(directory.GetPath() / "Logs" / "Player-prev.log");
   CHECK(previous.find("first run") != std::string::npos);
}
