#include "Pikzel/Platform/Process.h"

#include "Pikzel/Core/Filesystem.h"

#ifdef _WIN32
   #include <Windows.h>
   #include <shellapi.h>
#else
   #include <spawn.h>
   #include <sys/wait.h>
   #include <unistd.h>
#endif

#include <array>
#include <format>
#include <stdexcept>
#include <vector>

#ifndef _WIN32
extern char** environ;
#endif

namespace Pikzel {

#ifdef _WIN32

namespace {

// Windows passes a program one command line, which it splits into arguments itself, by the
// rules of CommandLineToArgvW: an argument with spaces or quotes is wrapped in quotes, quotes
// inside it are escaped with a backslash, and backslashes are doubled only where they come
// before a quote.
void
AppendQuoted(std::wstring& commandLine, const std::wstring& argument) {
   if (!commandLine.empty()) {
      commandLine += L' ';
   }
   if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
      commandLine += argument;
      return;
   }
   commandLine += L'"';
   size_t backslashes = 0;
   for (const wchar_t character : argument) {
      if (character == L'\\') {
         ++backslashes;
         continue;
      }
      if (character == L'"') {
         commandLine.append(backslashes * 2 + 1, L'\\');
      } else {
         commandLine.append(backslashes, L'\\');
      }
      backslashes = 0;
      commandLine += character;
   }
   commandLine.append(backslashes * 2, L'\\');
   commandLine += L'"';
}


class ScopedHandle {
public:
   ScopedHandle() = default;
   explicit ScopedHandle(HANDLE handle)
   : m_Handle(handle) {}

   ~ScopedHandle() {
      Close();
   }

   ScopedHandle(const ScopedHandle&) = delete;
   ScopedHandle& operator=(const ScopedHandle&) = delete;

   void Close() {
      if (m_Handle) {
         CloseHandle(m_Handle);
         m_Handle = nullptr;
      }
   }

   HANDLE Get() const {
      return m_Handle;
   }

   HANDLE* Put() {
      Close();
      return &m_Handle;
   }

private:
   HANDLE m_Handle = nullptr;
};

}


ProcessResult
RunProcess(const std::filesystem::path& program, const std::span<const std::string> arguments, const std::filesystem::path& workingDirectory) {
   std::wstring commandLine;
   AppendQuoted(commandLine, program.wstring());
   for (const std::string& argument : arguments) {
      AppendQuoted(commandLine, Filesystem::FromUtf8(argument).wstring());
   }

   // The program writes into one end of a pipe, standard output and standard error alike, and
   // this reads the other. Only the write end is inherited.
   SECURITY_ATTRIBUTES security{.nLength = sizeof(SECURITY_ATTRIBUTES), .lpSecurityDescriptor = nullptr, .bInheritHandle = TRUE};
   ScopedHandle readPipe;
   ScopedHandle writePipe;
   if (!CreatePipe(readPipe.Put(), writePipe.Put(), &security, 0) || !SetHandleInformation(readPipe.Get(), HANDLE_FLAG_INHERIT, 0)) {
      throw std::runtime_error(std::format("Failed to create a pipe to run {} (error {})", Filesystem::ToUtf8(program), GetLastError()));
   }

   STARTUPINFOW startup{.cb = sizeof(STARTUPINFOW)};
   startup.dwFlags = STARTF_USESTDHANDLES;
   startup.hStdInput = nullptr; // the program reads nothing
   startup.hStdOutput = writePipe.Get();
   startup.hStdError = writePipe.Get();

   PROCESS_INFORMATION process{};
   const std::wstring directory = workingDirectory.wstring();
   if (!CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, directory.empty() ? nullptr : directory.c_str(), &startup, &process)) {
      throw std::runtime_error(std::format("Failed to run {} (error {})", Filesystem::ToUtf8(program), GetLastError()));
   }
   const ScopedHandle processHandle(process.hProcess);
   const ScopedHandle threadHandle(process.hThread);

   // This process's copy of the write end is closed, so that reading ends once the program (and
   // anything it started that inherited the pipe) has exited.
   writePipe.Close();

   ProcessResult result;
   std::array<char, 4096> buffer;
   DWORD bytesRead = 0;
   while (ReadFile(readPipe.Get(), buffer.data(), static_cast<DWORD>(buffer.size()), &bytesRead, nullptr) && bytesRead > 0) {
      result.output.append(buffer.data(), bytesRead);
   }

   WaitForSingleObject(process.hProcess, INFINITE);
   DWORD exitCode = 0;
   GetExitCodeProcess(process.hProcess, &exitCode);
   result.exitCode = static_cast<int>(exitCode);
   return result;
}


void
StartProcess(const std::filesystem::path& program, const std::span<const std::string> arguments, const std::filesystem::path& workingDirectory) {
   std::wstring commandLine;
   AppendQuoted(commandLine, program.wstring());
   for (const std::string& argument : arguments) {
      AppendQuoted(commandLine, Filesystem::FromUtf8(argument).wstring());
   }

   // Unlike RunProcess, nothing is inherited and no window is hidden: the program is an
   // application of its own, such as an IDE, not a tool whose output is wanted.
   STARTUPINFOW startup{.cb = sizeof(STARTUPINFOW)};
   PROCESS_INFORMATION process{};
   const std::wstring directory = workingDirectory.wstring();
   if (!CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr, directory.empty() ? nullptr : directory.c_str(), &startup, &process)) {
      throw std::runtime_error(std::format("Failed to start {} (error {})", Filesystem::ToUtf8(program), GetLastError()));
   }
   CloseHandle(process.hThread);
   CloseHandle(process.hProcess);
}


// ShellExecute is what Explorer uses to open what is double-clicked: it looks up the file type's
// or URL scheme's association in the registry. It reports failure as a value of 32 or less.
void
OpenWithDefaultApplication(const std::string& target) {
   const std::wstring wideTarget = Filesystem::FromUtf8(target).wstring();
   const auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", wideTarget.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
   if (result <= 32) {
      throw std::runtime_error(std::format("Nothing could open '{}' (ShellExecute error {})", target, result));
   }
}

#else

ProcessResult
RunProcess(const std::filesystem::path& program, const std::span<const std::string> arguments, const std::filesystem::path& workingDirectory) {
   int pipeEnds[2];
   if (pipe(pipeEnds) != 0) {
      throw std::runtime_error(std::format("Failed to create a pipe to run {}", Filesystem::ToUtf8(program)));
   }

   posix_spawn_file_actions_t actions;
   posix_spawn_file_actions_init(&actions);
   posix_spawn_file_actions_addclose(&actions, pipeEnds[0]);
   posix_spawn_file_actions_adddup2(&actions, pipeEnds[1], STDOUT_FILENO);
   posix_spawn_file_actions_adddup2(&actions, pipeEnds[1], STDERR_FILENO);
   posix_spawn_file_actions_addclose(&actions, pipeEnds[1]);
   if (!workingDirectory.empty()) {
      posix_spawn_file_actions_addchdir_np(&actions, workingDirectory.c_str());
   }

   const std::string programName = program.string();
   std::vector<char*> argv;
   argv.push_back(const_cast<char*>(programName.c_str()));
   for (const std::string& argument : arguments) {
      argv.push_back(const_cast<char*>(argument.c_str()));
   }
   argv.push_back(nullptr);

   pid_t pid = 0;
   const int spawnResult = posix_spawnp(&pid, programName.c_str(), &actions, nullptr, argv.data(), environ);
   posix_spawn_file_actions_destroy(&actions);
   close(pipeEnds[1]);
   if (spawnResult != 0) {
      close(pipeEnds[0]);
      throw std::runtime_error(std::format("Failed to run {} (error {})", programName, spawnResult));
   }

   ProcessResult result;
   std::array<char, 4096> buffer;
   ssize_t bytesRead = 0;
   while ((bytesRead = read(pipeEnds[0], buffer.data(), buffer.size())) > 0) {
      result.output.append(buffer.data(), static_cast<size_t>(bytesRead));
   }
   close(pipeEnds[0]);

   int status = 0;
   waitpid(pid, &status, 0);
   result.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
   return result;
}


// A program started with posix_spawn stays this process's child, and when it exits it lingers as
// a zombie until this process waits for it, which, for a program left running, it never does. So
// the program is started by a short-lived intermediate child instead, which is waited for here:
// once it has exited, the program is adopted by init, which waits for it.
void
StartProcess(const std::filesystem::path& program, const std::span<const std::string> arguments, const std::filesystem::path& workingDirectory) {
   posix_spawn_file_actions_t actions;
   posix_spawn_file_actions_init(&actions);
   if (!workingDirectory.empty()) {
      posix_spawn_file_actions_addchdir_np(&actions, workingDirectory.c_str());
   }
   const std::string programName = program.string();
   std::vector<char*> argv;
   argv.push_back(const_cast<char*>(programName.c_str()));
   for (const std::string& argument : arguments) {
      argv.push_back(const_cast<char*>(argument.c_str()));
   }
   argv.push_back(nullptr);

   const pid_t intermediate = fork();
   if (intermediate < 0) {
      posix_spawn_file_actions_destroy(&actions);
      throw std::runtime_error(std::format("Failed to start {}", programName));
   }
   if (intermediate == 0) {
      setsid();
      pid_t pid = 0;
      const int spawnResult = posix_spawnp(&pid, programName.c_str(), &actions, nullptr, argv.data(), environ);
      _exit(spawnResult == 0 ? 0 : 1);
   }
   posix_spawn_file_actions_destroy(&actions);
   int status = 0;
   waitpid(intermediate, &status, 0);
   if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
      throw std::runtime_error(std::format("Failed to start {}", programName));
   }
}


void
OpenWithDefaultApplication(const std::string& target) {
   #ifdef __APPLE__
   const std::filesystem::path opener = "open";
   #else
   const std::filesystem::path opener = "xdg-open";
   #endif
   const std::array<std::string, 1> arguments = {target};
   StartProcess(opener, arguments);
}

#endif

}
