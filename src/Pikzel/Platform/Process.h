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

// Starts a program, as a user would start an application, and returns without waiting for it:
// the program carries on after this one exits, and nothing is read from it. The program is found
// as RunProcess finds it, and its arguments are passed as RunProcess passes them.
//
// Throws std::runtime_error if the program cannot be started.
void StartProcess(const std::filesystem::path& program, std::span<const std::string> arguments, const std::filesystem::path& workingDirectory = {});

// Opens a file, folder or URL with whatever the operating system opens it with when it is
// double-clicked: the program associated with a file's type, the file manager for a folder, the
// program registered for a URL's scheme (a browser for https, an IDE for vscode:, and so on).
// target is UTF-8. Returns without waiting.
//
// Throws std::runtime_error if nothing could be started to open it.
void OpenWithDefaultApplication(const std::string& target);

}
