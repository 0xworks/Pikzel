#pragma once

#include <filesystem>

namespace Pikzel {

// Whether MoveToTrash keeps what it removes where the user can get it back. On Windows it goes
// to the Recycle Bin. Elsewhere, so far, it is deleted outright, and the editor's confirmation
// says so.
#ifdef _WIN32
inline constexpr bool IsTrashRecoverable = true;
#else
inline constexpr bool IsTrashRecoverable = false;
#endif

// Removes a file, or a folder and everything in it: to the Recycle Bin on Windows, from where
// it can be restored, and deleted outright elsewhere (see IsTrashRecoverable). The asset browser
// deletes the user's source files with it, which may be the only copy of hours of work, so a
// mistaken delete should be one that can be undone wherever the platform allows it.
//
// Throws std::runtime_error if it could not be removed.
void MoveToTrash(const std::filesystem::path& path);

}
