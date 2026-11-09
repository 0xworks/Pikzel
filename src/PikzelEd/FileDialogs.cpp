#include "PikzelEd/FileDialogs.h"

#include <nfd.h>

#include <cstdint>
#include <format>
#include <stdexcept>
#include <string_view>
#include <variant>
#include <vector>

namespace Pikzel {

namespace {

// The dialog's parent, as nativefiledialog-extended describes windows. Window hands out plain OS
// handles, so the editor does not need GLFW (or NFDe's GLFW helper header) to get one.
nfdwindowhandle_t ToNfdWindow(const NativeWindowHandle& handle) {
   if (const auto* win32 = std::get_if<Win32WindowHandle>(&handle)) {
      return {.type = NFD_WINDOW_HANDLE_TYPE_WINDOWS, .handle = win32->hwnd};
   }
   if (const auto* x11 = std::get_if<X11WindowHandle>(&handle)) {
      // An X11 Window is an integer ID, which NFDe carries in its pointer-sized handle.
      return {.type = NFD_WINDOW_HANDLE_TYPE_X11, .handle = reinterpret_cast<void*>(static_cast<uintptr_t>(x11->window))};
   }
   if (const auto* wayland = std::get_if<WaylandWindowHandle>(&handle)) {
      return {.type = NFD_WINDOW_HANDLE_TYPE_WAYLAND, .handle = wayland->surface};
   }
   return {};
}


std::vector<nfdu8filteritem_t> ToNfdFilters(const std::span<const FileFilter> filters) {
   std::vector<nfdu8filteritem_t> items;
   items.reserve(filters.size());
   for (const FileFilter& filter : filters) {
      items.push_back({.name = filter.name, .spec = filter.extensions});
   }
   return items;
}


// NFDe's strings are UTF-8 on every platform (the ...U8 functions). path::string() would use the
// system's narrow encoding instead, which on Windows is often not UTF-8.
std::string ToUtf8(const std::filesystem::path& path) {
   const std::u8string text = path.u8string();
   return {text.begin(), text.end()};
}


const char* NullIfEmpty(const std::string& text) {
   return text.empty() ? nullptr : text.c_str();
}


// Turns NFDe's result into a path, nothing (cancelled), or an exception, and frees its string.
std::optional<std::filesystem::path> TakeResult(const nfdresult_t result, nfdu8char_t* const path) {
   if (result == NFD_CANCEL) {
      return std::nullopt;
   }
   if (result != NFD_OKAY) {
      throw std::runtime_error(std::format("The file dialog failed: {}", NFD_GetError()));
   }
   const std::string_view text(path);
   std::filesystem::path chosen(std::u8string(text.begin(), text.end()));
   NFD_FreePathU8(path);
   return chosen;
}

}


FileDialogs::FileDialogs(const Window& parent)
: m_Parent(parent.GetNativeHandle()) {
   if (NFD_Init() != NFD_OKAY) {
      throw std::runtime_error(std::format("Failed to initialise file dialogs: {}", NFD_GetError()));
   }
#if defined(__linux__)
   // Under Wayland, the portal needs the application's display connection to place the dialog
   // over its window.
   if (const auto* wayland = std::get_if<WaylandWindowHandle>(&m_Parent)) {
      NFD_SetWaylandDisplay(static_cast<wl_display*>(wayland->display));
   }
#endif
}


FileDialogs::~FileDialogs() {
   NFD_Quit();
}


std::optional<std::filesystem::path> FileDialogs::Open(const std::span<const FileFilter> filters, const std::filesystem::path& directory) const {
   const std::vector<nfdu8filteritem_t> items = ToNfdFilters(filters);
   const std::string defaultPath = ToUtf8(directory);
   const nfdopendialogu8args_t args = {
      .filterList = items.data(),
      .filterCount = static_cast<nfdfiltersize_t>(items.size()),
      .defaultPath = NullIfEmpty(defaultPath),
      .parentWindow = ToNfdWindow(m_Parent),
   };
   nfdu8char_t* path = nullptr;
   const nfdresult_t result = NFD_OpenDialogU8_With(&path, &args);
   return TakeResult(result, path);
}


std::optional<std::filesystem::path> FileDialogs::Save(const std::span<const FileFilter> filters, const std::filesystem::path& directory, const std::string& name) const {
   const std::vector<nfdu8filteritem_t> items = ToNfdFilters(filters);
   const std::string defaultPath = ToUtf8(directory);
   const nfdsavedialogu8args_t args = {
      .filterList = items.data(),
      .filterCount = static_cast<nfdfiltersize_t>(items.size()),
      .defaultPath = NullIfEmpty(defaultPath),
      .defaultName = NullIfEmpty(name),
      .parentWindow = ToNfdWindow(m_Parent),
   };
   nfdu8char_t* path = nullptr;
   const nfdresult_t result = NFD_SaveDialogU8_With(&path, &args);
   return TakeResult(result, path);
}


std::optional<std::filesystem::path> FileDialogs::PickFolder(const std::filesystem::path& directory) const {
   const std::string defaultPath = ToUtf8(directory);
   const nfdpickfolderu8args_t args = {
      .defaultPath = NullIfEmpty(defaultPath),
      .parentWindow = ToNfdWindow(m_Parent),
   };
   nfdu8char_t* path = nullptr;
   const nfdresult_t result = NFD_PickFolderU8_With(&path, &args);
   return TakeResult(result, path);
}

}
