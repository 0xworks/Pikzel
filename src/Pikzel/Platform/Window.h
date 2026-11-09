#pragma once

#include <cstdint>
#include <string>
#include <variant>

struct GLFWwindow;

namespace Pikzel {

struct WindowSettings {
   std::string title = "Pikzel";
   // The size of the drawable area, at 100% display scale. See isScaledToMonitor.
   uint32_t width = 1280;
   uint32_t height = 720;
   bool isResizable = true;
   // Open maximized. width and height are then the size the window returns to when it is
   // restored.
   bool isMaximized = false;

   // Scale the window with the display's scale setting (Windows' "Scale" in display
   // settings, for example 150%), so it looks the same size on any display. The window is
   // also resized when it moves to a monitor with a different scale.
   //
   // On Windows and X11, window sizes are in pixels; this multiplies them by the content
   // scale. On macOS and Wayland window sizes are already in scaled units, and this has no
   // effect.
   bool isScaledToMonitor = true;
};

// Operating-system handles that identify a window to a graphics API.
//
// The renderer needs these to create a swap chain, but the platform layer should not
// depend on the renderer (or the other way round on GLFW), so the window hands out plain
// OS handles and the renderer converts them into whatever its graphics API expects.
struct Win32WindowHandle {
   void* hwnd = nullptr; // HWND
};

struct X11WindowHandle {
   void* display = nullptr; // Display*
   uint64_t window = 0;     // Window
};

struct WaylandWindowHandle {
   void* display = nullptr; // wl_display*
   void* surface = nullptr; // wl_surface*
};

using NativeWindowHandle = std::variant<Win32WindowHandle, X11WindowHandle, WaylandWindowHandle>;

struct FramebufferSize {
   uint32_t width = 0;
   uint32_t height = 0;
};

enum class MouseButton : uint8_t {
   Left,
   Right,
   Middle,
};

// A cursor position in screen coordinates, relative to the top-left corner of the window's
// drawable area. Screen coordinates can differ from pixels on high-DPI displays.
struct CursorPosition {
   double x = 0.0;
   double y = 0.0;
};

// A desktop window, implemented with GLFW.
//
// The window creates no graphics context of its own (GLFW_NO_API): rendering into it is
// the job of a swap chain created by the renderer.
//
// GLFW is a process-wide library that must be initialised before the first window is
// created and terminated after the last is destroyed. Window does this itself by counting
// live windows, so applications never call GLFW directly. Like GLFW itself, windows must
// be created, used and destroyed on the main thread.
class Window {
public:
   explicit Window(const WindowSettings& settings = {});
   ~Window();

   Window(const Window&) = delete;
   Window& operator=(const Window&) = delete;
   Window(Window&&) = delete;
   Window& operator=(Window&&) = delete;

   // Processes pending events for all windows. Call once per frame.
   static void PollEvents();

   // Blocks until at least one event is available, then processes it. Useful while a
   // window is minimised, to avoid spinning when there is nothing to draw.
   static void WaitEvents();

   bool ShouldClose() const;

   // The text in the window's title bar, encoded as UTF-8.
   void SetTitle(const std::string& title);

   // The size of the window's drawable area in pixels. On high-DPI displays this can
   // differ from the window size in screen coordinates. Zero while the window is minimised.
   FramebufferSize GetFramebufferSize() const;

   bool IsMinimized() const;

   // Whether the window has the keyboard focus. A program can check what changed on disk while
   // it was in the background when this turns true again, as the editor does with assets.
   bool IsFocused() const;

   // The ratio between the display's current scale setting and its default: 1 at 100%,
   // 1.5 at 150%, and so on. It changes when the window moves to a monitor with a different
   // scale, or the user changes the setting. Interfaces use it to size text and controls so
   // that they look the same physical size on any display.
   //
   // The horizontal and vertical scales are the same on every platform GLFW supports in
   // practice, so a single value is returned.
   float GetContentScale() const;

   NativeWindowHandle GetNativeHandle() const;

   // Mouse input, as of the last PollEvents() or WaitEvents().
   //
   // This is deliberately minimal: enough for an example to drive a camera. An input
   // subsystem (keyboard, gamepads, action mapping, routing input between the game and the
   // editor) will replace it once there are real requirements to design it around.
   bool IsMouseButtonDown(MouseButton button) const;
   CursorPosition GetCursorPosition() const;

   // Returns how far the mouse wheel has scrolled vertically since the last call, in wheel
   // "notches" (positive away from the user), and resets the count. GLFW only reports
   // scrolling as events, so the window accumulates them until they are read.
   double ConsumeScrollDelta();

   // Platform internal: the underlying GLFW window, for code that is itself built on GLFW,
   // such as the editor's Dear ImGui platform backend. Everything else should use the
   // functions above, so that the engine is not tied to GLFW beyond this class.
   GLFWwindow* GetGlfwWindow() const;

private:
   GLFWwindow* m_Window = nullptr;
   double m_ScrollDelta = 0.0;
};

}
