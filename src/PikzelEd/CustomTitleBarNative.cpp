// CustomTitleBar on platforms without a backend of their own: the window keeps its native title
// bar, and this does nothing.
//
// A macOS backend would hide the title and make the content view full size, keeping the native
// window buttons. On Linux, X11 would need an undecorated window that asks the window manager to
// move and resize it (_NET_WM_MOVERESIZE), and Wayland the input serials that GLFW does not expose.

#include "PikzelEd/CustomTitleBar.h"

#include <utility>

namespace Pikzel {

CustomTitleBar::CustomTitleBar(Window& window)
: m_Window(window) {}


CustomTitleBar::~CustomTitleBar() = default;


bool
CustomTitleBar::IsEnabled() const {
   return false;
}


void
CustomTitleBar::SetLayout(TitleBarLayout layout) {
   m_Layout = std::move(layout);
}


bool
CustomTitleBar::IsMaximizeHovered() const {
   return m_IsMaximizeHovered;
}


bool
CustomTitleBar::HandlesMaximizeClicks() const {
   return false;
}

}
