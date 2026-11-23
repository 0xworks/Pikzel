#pragma once

#include <vector>

namespace Pikzel {

class Window;

// A rectangle in the window's client area, in pixels, with the origin at its top left: the
// same space as Dear ImGui's coordinates for the main viewport.
struct TitleBarRect {
   float minX = 0.0f;
   float minY = 0.0f;
   float maxX = 0.0f;
   float maxY = 0.0f;

   bool Contains(const float x, const float y) const {
      return x >= minX && x < maxX && y >= minY && y < maxY;
   }
};

// Where the program drew the parts of its title bar this frame.
struct TitleBarLayout {
   // The whole bar. Wherever it is not covered by one of the rects below, it acts as the window's
   // caption: dragging it moves the window, and double-clicking it maximizes or restores.
   TitleBarRect caption;
   // Menus, buttons and anything else in the bar that takes clicks itself.
   std::vector<TitleBarRect> interactive;
   TitleBarRect maximizeButton;
   // False while the bar should not move the window, such as while a menu is open, when a click
   // anywhere must reach ImGui to close it.
   bool isCaptionEnabled = true;
};

// Replaces the operating system's title bar with one the program draws itself with ImGui: the
// editor's menu bar, and the project launcher's header.
//
// The window keeps its native frame, so the operating system still provides resizing from the
// edges, snapping, the drop shadow and the animations: only the caption is removed, and the
// program's own bar is drawn where it was. Each frame, the program tells the title bar where it
// drew the parts of the bar (SetLayout), so that the operating system can treat the empty part
// as the caption and pass everything else on to ImGui.
//
// The platform-specific work is done by one backend file per platform. Windows has one
// (CustomTitleBarWin32.cpp). On other platforms the window keeps its native title bar,
// IsEnabled() is false, and the program draws its bar without window buttons. The window
// buttons themselves are ImGui buttons, the same on every platform (CustomTitleBar.cpp).
//
// Create it after the window and before Dear ImGui's platform backend, and destroy it in the
// reverse order (see CustomTitleBarWin32.cpp for why).
class CustomTitleBar {
public:
   explicit CustomTitleBar(Window& window);
   ~CustomTitleBar();

   CustomTitleBar(const CustomTitleBar&) = delete;
   CustomTitleBar& operator=(const CustomTitleBar&) = delete;
   CustomTitleBar(CustomTitleBar&&) = delete;
   CustomTitleBar& operator=(CustomTitleBar&&) = delete;

   // Whether the native title bar has been replaced, and the program should draw the window's
   // buttons itself.
   bool IsEnabled() const;

   void SetLayout(TitleBarLayout layout);

   // Draws minimize, maximize and close in the current ImGui window, as tall as height, with
   // their top right corner at (right, top), and adds them to layout. A window that cannot be
   // resized has no maximize button. Returns the left edge of the leftmost button.
   float DrawWindowButtons(TitleBarLayout& layout, float right, float top, float height);

   // Whether the mouse is over the maximize button. On Windows, the operating system owns the
   // mouse while it is over that button (so that it can show the snap layouts), and ImGui does
   // not see it there: the button's hover is reported from here instead.
   bool IsMaximizeHovered() const;

   // Whether the operating system acts on clicks on the maximize button itself, so the drawn
   // button must not. True on Windows.
   //
   // While the mouse is over a part of the bar that the operating system owns, ImGui's GLFW
   // backend keeps polling the cursor's position, so ImGui knows where it is. When it comes back
   // into the client area at exactly the pixel where it left, GLFW reports no movement (it only
   // reports positions that changed), and ImGui is left with the position over the maximize
   // button. A click there would otherwise press ImGui's maximize button instead of the button
   // under the mouse.
   bool HandlesMaximizeClicks() const;

private:
   Window& m_Window;
   TitleBarLayout m_Layout;
   bool m_IsMaximizeHovered = false;

#if defined(_WIN32)
   // The window procedure in place before this one was installed, which handles everything
   // the title bar does not (a WNDPROC).
   void* m_PreviousWindowProc = nullptr;
   // Whether the mouse button went down on the maximize button, which Windows reports to the
   // window procedure rather than to ImGui.
   bool m_IsMaximizePressed = false;
   friend struct CustomTitleBarWin32;
#endif
};

}
