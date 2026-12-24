// The Windows backend of CustomTitleBar.
//
// The window stays an ordinary decorated window, and its window procedure is subclassed: the
// procedure GLFW installed is replaced by one that handles a few messages itself and passes
// everything else on. This is what browsers, Visual Studio Code and Windows Terminal do.
//
// The obvious alternative, an undecorated window (GLFW_DECORATED false), would remove the caption
// too, but along with everything else the frame provides: resizing from the edges, Aero Snap and
// the snap layouts, the drop shadow and the minimize and maximize animations. Getting those back
// means reimplementing them, and some, such as the snap layouts, cannot be.
//
// Three messages do the work:
//
// - WM_NCCALCSIZE says how much of the window is the client area. The default leaves out the
//   frame and the caption; here the caption is given to the client area too, so that the program
//   draws there. The frame on the other three sides is kept, and with it the native resizing.
// - WM_NCHITTEST asks what part of the window is under the mouse. Over the program's title bar the
//   answer is the caption (HTCAPTION) where it is empty, so that Windows moves the window and
//   maximizes it on a double-click, and the client area (HTCLIENT) over menus and buttons, so that
//   the clicks reach ImGui. Over the maximize button it is HTMAXBUTTON, which makes Windows 11
//   show its snap layouts there.
// - The non-client mouse messages for HTMAXBUTTON, which Windows would otherwise handle with an
//   old-style button of its own.
//
// The window procedure runs inside glfwPollEvents, on the main thread, so it can read the layout
// the program set without synchronisation. It never calls into ImGui: the program publishes plain
// rectangles each frame, and those are all it needs.

#include "PikzelEd/CustomTitleBar.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Platform/Window.h"

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>

#include <utility>
#include <variant>

namespace Pikzel {

namespace {

// The property on the window that leads from its HWND back to the CustomTitleBar. GLFW keeps its
// own window pointer in a property too, and the user data slot (GWLP_USERDATA) is left alone.
constexpr const wchar_t* TitleBarProperty = L"Pikzel.CustomTitleBar";


// The thickness of the window's sizing frame, at the window's display scale.
SIZE
GetFrameThickness(const HWND hwnd) {
   const UINT dpi = GetDpiForWindow(hwnd);
   const int padding = GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
   return {GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) + padding, GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) + padding};
}

}


// A friend of CustomTitleBar, so that the window procedure can reach its state.
struct CustomTitleBarWin32 {
   static LRESULT CALLBACK WindowProc(const HWND hwnd, const UINT message, const WPARAM wParam, const LPARAM lParam) {
      auto* titleBar = static_cast<CustomTitleBar*>(GetPropW(hwnd, TitleBarProperty));
      PKZL_ASSERT(titleBar);
      const auto previous = reinterpret_cast<WNDPROC>(titleBar->m_PreviousWindowProc);

      switch (message) {
         case WM_NCCALCSIZE: {
            if (wParam == FALSE) {
               break;
            }
            // Let Windows work out the standard frame, then move the top of the client area back
            // up over the caption. A maximized window hangs over the edges of the monitor by the
            // thickness of its frame, which the other three sides allow for already; the top is
            // inset by the same amount, or the menu bar would be cut off.
            auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
            const LONG windowTop = params->rgrc[0].top;
            const LRESULT result = CallWindowProcW(previous, hwnd, message, wParam, lParam);
            if (result != 0) {
               return result;
            }
            params->rgrc[0].top = windowTop;
            if (IsZoomed(hwnd)) {
               params->rgrc[0].top += GetFrameThickness(hwnd).cy;
            }
            return 0;
         }

         case WM_NCHITTEST: {
            // The default finds the frame on the left, right and bottom, which are still there.
            const LRESULT hit = CallWindowProcW(previous, hwnd, message, wParam, lParam);
            if (hit != HTCLIENT) {
               return hit;
            }
            return HitTest(*titleBar, hwnd, {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
         }

         // While the mouse is over the maximize button, it is in the non-client area, and the
         // client area (GLFW, and so ImGui) hears nothing of it. The hover is tracked here so that
         // the program can still draw the button highlighted.
         case WM_NCMOUSEMOVE: {
            const bool isOverMaximize = wParam == HTMAXBUTTON;
            if (isOverMaximize && !titleBar->m_IsMaximizeHovered) {
               TRACKMOUSEEVENT track = {.cbSize = sizeof(TRACKMOUSEEVENT), .dwFlags = TME_LEAVE | TME_NONCLIENT, .hwndTrack = hwnd};
               TrackMouseEvent(&track);
            }
            titleBar->m_IsMaximizeHovered = isOverMaximize;
            break;
         }
         case WM_NCMOUSELEAVE:
         case WM_MOUSEMOVE:
            titleBar->m_IsMaximizeHovered = false;
            titleBar->m_IsMaximizePressed = false;
            break;

         // Windows would press an old-style maximize button of its own, and draw it over the
         // program's. The press is swallowed, and the click acted on when the button is released,
         // only if it was pressed there too, as with any button.
         case WM_NCLBUTTONDOWN:
         case WM_NCLBUTTONDBLCLK:
            if (wParam == HTMAXBUTTON) {
               titleBar->m_IsMaximizePressed = true;
               return 0;
            }
            break;
         case WM_NCLBUTTONUP: {
            const bool wasPressed = std::exchange(titleBar->m_IsMaximizePressed, false);
            if (wParam == HTMAXBUTTON) {
               if (wasPressed) {
                  ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
               }
               return 0;
            }
            break;
         }

         default:
            break;
      }
      return CallWindowProcW(previous, hwnd, message, wParam, lParam);
   }

   // What a point in the client area, in screen coordinates, is: the top edge of the frame, the
   // maximize button, the caption or the client area.
   static LRESULT HitTest(const CustomTitleBar& titleBar, const HWND hwnd, POINT point) {
      ScreenToClient(hwnd, &point);

      // The top of the frame went with the caption, so its resizing edge is provided here: a
      // strip as deep as the frame's visible part, inside the client area. The rest of a native
      // frame's sizing area is invisible, outside the window, and there is no room for it above
      // the top. A maximized window has no edges to resize, and nor does one created without a
      // sizing frame (WS_THICKFRAME), such as the project launcher's.
      const bool isResizable = (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_THICKFRAME) != 0;
      if (isResizable && !IsZoomed(hwnd)) {
         const UINT dpi = GetDpiForWindow(hwnd);
         const int edge = GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi);
         if (point.y < edge) {
            RECT client = {};
            GetClientRect(hwnd, &client);
            const int corner = GetFrameThickness(hwnd).cx;
            if (point.x < corner) {
               return HTTOPLEFT;
            }
            if (point.x >= client.right - corner) {
               return HTTOPRIGHT;
            }
            return HTTOP;
         }
      }

      const TitleBarLayout& layout = titleBar.m_Layout;
      const auto x = static_cast<float>(point.x);
      const auto y = static_cast<float>(point.y);
      if (layout.maximizeButton.Contains(x, y)) {
         return HTMAXBUTTON;
      }
      if (!layout.isCaptionEnabled || !layout.caption.Contains(x, y)) {
         return HTCLIENT;
      }
      for (const TitleBarRect& rect : layout.interactive) {
         if (rect.Contains(x, y)) {
            return HTCLIENT;
         }
      }
      return HTCAPTION;
   }
};


namespace {

HWND
GetHwnd(const Window& window) {
   return static_cast<HWND>(std::get<Win32WindowHandle>(window.GetNativeHandle()).hwnd);
}

}


// Dear ImGui's GLFW backend subclasses the window procedure too, and puts back the procedure it
// replaced when it shuts down. Subclassing has to be undone in the reverse order it was done:
// if ImGui had subclassed first, this would put ImGui's procedure back after ImGui had gone. So the
// title bar is created before ImGui and destroyed after it.
CustomTitleBar::CustomTitleBar(Window& window)
: m_Window(window) {
   const HWND hwnd = GetHwnd(m_Window);
   SetPropW(hwnd, TitleBarProperty, this);
   m_PreviousWindowProc = reinterpret_cast<void*>(SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&CustomTitleBarWin32::WindowProc)));

   // The desktop window manager draws the shadow only for windows with a frame. Extending the
   // frame into the client area by a pixel keeps the shadow (and on Windows 11 the rounded
   // corners and the border) now that the caption is part of the client area; the program draws
   // over that pixel.
   const MARGINS margins = {1, 1, 1, 1};
   DwmExtendFrameIntoClientArea(hwnd, &margins);

   // Windows asks for WM_NCCALCSIZE again only when the frame changes.
   SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}


CustomTitleBar::~CustomTitleBar() {
   const HWND hwnd = GetHwnd(m_Window);
   [[maybe_unused]] const LONG_PTR current = SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(m_PreviousWindowProc));
   PKZL_ASSERT(current == reinterpret_cast<LONG_PTR>(&CustomTitleBarWin32::WindowProc), "the window procedure was subclassed after the title bar and not put back");
   RemovePropW(hwnd, TitleBarProperty);
   SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}


bool
CustomTitleBar::IsEnabled() const {
   return true;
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
   return true;
}

}
