#pragma once

#include "Pikzel/Input/InputState.h"

#include <chrono>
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

   // Fill the primary monitor rather than open a window: full screen at the monitor's current
   // resolution and refresh rate, so the display does not switch modes, which is slow and
   // rearranges every other window. width, height and isMaximized are then ignored.
   bool isFullscreen = false;

   // Open hidden, to be shown with Window::Show once there is something in it. Until a program
   // presents its first frame, the system fills the window with a blank (usually white)
   // background, which flashes up while the program loads. Full-screen windows ignore this.
   bool isVisible = true;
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

struct WindowSize {
   uint32_t width = 0;
   uint32_t height = 0;
};

enum class CursorMode {
   // The cursor is shown and moves freely, in and out of the window.
   Normal,
   // The cursor is hidden and held in the window, and its position is no longer limited to the
   // window: it keeps changing however far the mouse moves, so the cursor delta works for
   // turning a camera all the way round. Where the platform supports it, mouse motion is read
   // raw, without the operating system's pointer acceleration, as games usually want.
   Captured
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
   // As above, but returns once timeout has passed even if no event arrived: for a program with
   // work in the background to look after meanwhile, which sends no events as it finishes.
   static void WaitEvents(std::chrono::duration<double> timeout);

   bool ShouldClose() const;
   // Asks the window to close, as its close button would: ShouldClose() turns true.
   void RequestClose();
   // Takes back a request to close, so ShouldClose() is false again: for a program that asks
   // the user first, such as about unsaved changes.
   void CancelClose();

   // Shrinks the window to the taskbar or dock, fills the screen with it, and puts it back to
   // its size and position before either. For programs that draw the window's buttons
   // themselves, such as the editor in its own title bar.
   void Minimize();
   void Maximize();
   void Restore();
   bool IsMaximized() const;

   // Switches between filling the primary monitor, as WindowSettings::isFullscreen opens it, and a
   // window. Leaving full screen puts the window back where it was and at the size it had,
   // maximized again if it was; a window opened full screen goes to the size it was asked for,
   // centred on the monitor. The framebuffer changes size, which the swap chain picks up at its next
   // frame. Like the rest of the window, only on the main thread.
   void SetFullscreen(bool isFullscreen);
   bool IsFullscreen() const;
   // Shows a window opened hidden (WindowSettings::isVisible), giving it the focus.
   void Show();
   // Whether the user can resize the window, as created (see WindowSettings::isResizable).
   bool IsResizable() const;

   // The text in the window's title bar, encoded as UTF-8.
   void SetTitle(const std::string& title);

   // The size of the window's drawable area in pixels. On high-DPI displays this can
   // differ from the window size in screen coordinates. Zero while the window is minimised.
   FramebufferSize GetFramebufferSize() const;

   // The size of the window's drawable area in screen coordinates, the units cursor positions
   // are in (InputFrame::cursorPosition). The same as the framebuffer size on Windows and X11;
   // smaller on macOS and Wayland at a display scale above 100%. Zero while minimised.
   WindowSize GetSize() const;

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

   // Returns the state of the input devices as of the last PollEvents() or WaitEvents(), and
   // starts collecting the next frame: the keys and buttons pressed, the scrolling and the text
   // typed since this was last called are cleared. Call once per frame, after polling events,
   // and pass the result to an InputState (see Input/InputState.h).
   //
   // Keys and mouse buttons are recorded from GLFW's events as they arrive. Gamepads have no
   // events and are read here. When the window loses the focus every key and button is released,
   // because the operating system sends the release of a key held at the time to whichever
   // window has the focus by then, and it would otherwise stay down here.
   InputFrame ConsumeInputFrame();

   void SetCursorMode(CursorMode mode);
   CursorMode GetCursorMode() const;

   // Platform internal: the underlying GLFW window, for code that is itself built on GLFW,
   // such as the editor's Dear ImGui platform backend. Everything else should use the
   // functions above, so that the engine is not tied to GLFW beyond this class.
   GLFWwindow* GetGlfwWindow() const;

private:
   GLFWwindow* m_Window = nullptr;
   // Where the window was before it went full screen, in screen coordinates, to go back to.
   struct WindowedPlacement {
      int x = 0;
      int y = 0;
      int width = 0;
      int height = 0;
      bool isMaximized = false;
   };
   WindowedPlacement m_WindowedPlacement;
   // The frame of input being collected from GLFW's callbacks (see ConsumeInputFrame).
   InputFrame m_Input;
};

}
