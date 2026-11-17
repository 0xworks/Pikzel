#pragma once

#include <filesystem>
#include <span>
#include <string>

namespace Pikzel {

struct ProcessResult {
   int exitCode = 0;
   // Everything the program wrote to its standard output and standard error, interleaved as it
   // wrote it.
   std::string output;
};

// Runs a program to completion, as a tool such as a compiler is run, and returns its exit code and
// output. The program is found on the PATH if it is not a path; arguments are passed as they are,
// quoted as the platform needs. With a workingDirectory, the program runs there; otherwise in
// this program's. No console window is opened for it.
//
// Blocks until the program exits. Throws std::runtime_error if the program cannot be started.
ProcessResult RunProcess(const std::filesystem::path& program, std::span<const std::string> arguments, const std::filesystem::path& workingDirectory = {});

}
