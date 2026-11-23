#include "PikzelEd/Trash.h"
#include "Pikzel/Core/Filesystem.h"

#ifdef _WIN32
   #ifndef NOMINMAX
      #define NOMINMAX
   #endif
   #ifndef WIN32_LEAN_AND_MEAN
      #define WIN32_LEAN_AND_MEAN
   #endif
   #include <windows.h>
   #include <shellapi.h>
#endif

#include <format>
#include <stdexcept>
#include <string>
#include <system_error>

namespace Pikzel {

#ifdef _WIN32

// SHFileOperation is the simplest way to the Recycle Bin: IFileOperation, its successor, does the
// same through COM, at several times the length. FOF_ALLOWUNDO is what sends the file to the Recycle
// Bin rather than deleting it; the other flags keep the shell from showing dialogs of its own,
// since the editor has already asked. The path list ends with two nulls.
void
MoveToTrash(const std::filesystem::path& path) {
   std::wstring from = std::filesystem::absolute(path).make_preferred().wstring();
   from.push_back(L'\0');
   SHFILEOPSTRUCTW operation = {};
   operation.wFunc = FO_DELETE;
   operation.pFrom = from.c_str();
   operation.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
   const int result = SHFileOperationW(&operation);
   if (result != 0 || operation.fAnyOperationsAborted) {
      throw std::runtime_error(std::format("Cannot move '{}' to the Recycle Bin (error {})", Filesystem::ToUtf8(path), result));
   }
}

#else

void
MoveToTrash(const std::filesystem::path& path) {
   std::error_code error;
   std::filesystem::remove_all(path, error);
   if (error) {
      throw std::runtime_error(std::format("Cannot delete '{}': {}", Filesystem::ToUtf8(path), error.message()));
   }
}

#endif

}
