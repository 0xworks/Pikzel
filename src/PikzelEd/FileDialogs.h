#pragma once

#include "Pikzel/Platform/Window.h"

#include <filesystem>
#include <optional>
#include <span>
#include <string>

namespace Pikzel {

// A kind of file a dialog offers, such as {"Scene", "pkscene"}. extensions is a comma-separated
// list without dots: "gltf,glb".
struct FileFilter {
   const char* name = "";
   const char* extensions = "";
};

// The operating system's open and save dialogs, shown over a window (see nativefiledialog-extended
// in cmake/Dependencies.cmake).
//
// This keeps the library's C interface, its UTF-8 strings and its per-platform setup in one place:
// the rest of the editor deals in std::filesystem::path and std::optional, and does not include
// the library's headers.
//
// The dialogs are modal and block until the user closes them, so the frame loop stops while one
// is open. Create one FileDialogs, on the main thread, for the editor's lifetime: on Windows
// construction initialises COM for the thread, which the dialogs are built on.
class FileDialogs {
public:
   explicit FileDialogs(const Window& parent);
   ~FileDialogs();

   FileDialogs(const FileDialogs&) = delete;
   FileDialogs& operator=(const FileDialogs&) = delete;
   FileDialogs(FileDialogs&&) = delete;
   FileDialogs& operator=(FileDialogs&&) = delete;

   // Asks for an existing file. Returns nothing if the user cancels. directory, if not empty, is
   // where the dialog starts. Throws std::runtime_error if the dialog cannot be shown.
   std::optional<std::filesystem::path> Open(std::span<const FileFilter> filters, const std::filesystem::path& directory = {}) const;

   // Asks where to save a file. Returns nothing if the user cancels. The dialog starts in
   // directory, if not empty, with name filled in. Throws std::runtime_error if the dialog cannot
   // be shown.
   std::optional<std::filesystem::path> Save(std::span<const FileFilter> filters, const std::filesystem::path& directory = {}, const std::string& name = {}) const;

   // Asks for an existing folder. Returns nothing if the user cancels. The dialog starts in
   // directory, if not empty. Throws std::runtime_error if the dialog cannot be shown.
   std::optional<std::filesystem::path> PickFolder(const std::filesystem::path& directory = {}) const;

private:
   NativeWindowHandle m_Parent;
};

}
