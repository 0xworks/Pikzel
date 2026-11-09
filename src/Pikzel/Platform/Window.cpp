#include "Pikzel/Platform/Window.h"
#include "Pikzel/Core/Log.h"

#if defined(_WIN32)
   #define GLFW_EXPOSE_NATIVE_WIN32
#elif defined(__linux__)
   #define GLFW_EXPOSE_NATIVE_X11
   #define GLFW_EXPOSE_NATIVE_WAYLAND
#endif
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include <cassert>
#include <format>
#include <stdexcept>
#include <utility>

namespace Pikzel {

namespace {

// Number of live windows. GLFW is initialised when this goes from 0 to 1 and terminated
// when it returns to 0. Only touched on the main thread, so no synchronisation is needed.
int s_WindowCount = 0;


void GlfwErrorCallback(const int error, const char* description) {
   PKZL_CORE_LOG_ERROR("GLFW error {}: {}", error, description);
}

}


Window::Window(const WindowSettings& settings) {
   if (s_WindowCount == 0) {
      glfwSetErrorCallback(GlfwErrorCallback);
      if (!glfwInit()) {
         throw std::runtime_error("Failed to initialise GLFW");
      }
   }

   glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
   glfwWindowHint(GLFW_RESIZABLE, settings.isResizable ? GLFW_TRUE : GLFW_FALSE);
   glfwWindowHint(GLFW_MAXIMIZED, settings.isMaximized ? GLFW_TRUE : GLFW_FALSE);
   glfwWindowHint(GLFW_SCALE_TO_MONITOR, settings.isScaledToMonitor ? GLFW_TRUE : GLFW_FALSE);

   m_Window = glfwCreateWindow(static_cast<int>(settings.width), static_cast<int>(settings.height), settings.title.c_str(), nullptr, nullptr);
   if (!m_Window) {
      if (s_WindowCount == 0) {
         glfwTerminate();
      }
      throw std::runtime_error(std::format("Failed to create window '{}'", settings.title));
   }

   // GLFW callbacks receive the GLFW window; the user pointer leads back to this object.
   // Window cannot be moved, so the pointer stays valid for the GLFW window's lifetime.
   glfwSetWindowUserPointer(m_Window, this);
   glfwSetScrollCallback(m_Window, [](GLFWwindow* glfwWindow, double /*xOffset*/, const double yOffset) {
      static_cast<Window*>(glfwGetWindowUserPointer(glfwWindow))->m_ScrollDelta += yOffset;
   });

   ++s_WindowCount;
   const FramebufferSize size = GetFramebufferSize();
   PKZL_CORE_LOG_DEBUG("Created window '{}' ({}x{} pixels, content scale {})", settings.title, size.width, size.height, GetContentScale());
}


Window::~Window() {
   glfwDestroyWindow(m_Window);
   if (--s_WindowCount == 0) {
      glfwTerminate();
   }
}


void Window::PollEvents() {
   glfwPollEvents();
}


void Window::WaitEvents() {
   glfwWaitEvents();
}


bool Window::ShouldClose() const {
   return glfwWindowShouldClose(m_Window);
}


void Window::SetTitle(const std::string& title) {
   glfwSetWindowTitle(m_Window, title.c_str());
}


FramebufferSize Window::GetFramebufferSize() const {
   int width = 0;
   int height = 0;
   glfwGetFramebufferSize(m_Window, &width, &height);
   return {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
}


float Window::GetContentScale() const {
   float xScale = 1.0f;
   float yScale = 1.0f;
   glfwGetWindowContentScale(m_Window, &xScale, &yScale);
   return xScale;
}


bool Window::IsMinimized() const {
   const auto size = GetFramebufferSize();
   return size.width == 0 || size.height == 0;
}


bool Window::IsFocused() const {
   return glfwGetWindowAttrib(m_Window, GLFW_FOCUSED) == GLFW_TRUE;
}


NativeWindowHandle Window::GetNativeHandle() const {
#if defined(_WIN32)
   return Win32WindowHandle{glfwGetWin32Window(m_Window)};
#elif defined(__linux__)
   // A Linux build of GLFW can support both X11 and Wayland; which one is in use is
   // decided at run time.
   if (glfwGetPlatform() == GLFW_PLATFORM_WAYLAND) {
      return WaylandWindowHandle{glfwGetWaylandDisplay(), glfwGetWaylandWindow(m_Window)};
   }
   return X11WindowHandle{glfwGetX11Display(), static_cast<uint64_t>(glfwGetX11Window(m_Window))};
#else
   #error "Window::GetNativeHandle() is not implemented for this platform"
#endif
}


bool Window::IsMouseButtonDown(const MouseButton button) const {
   int glfwButton = GLFW_MOUSE_BUTTON_LEFT;
   switch (button) {
      case MouseButton::Left:
         glfwButton = GLFW_MOUSE_BUTTON_LEFT;
         break;
      case MouseButton::Right:
         glfwButton = GLFW_MOUSE_BUTTON_RIGHT;
         break;
      case MouseButton::Middle:
         glfwButton = GLFW_MOUSE_BUTTON_MIDDLE;
         break;
   }
   return glfwGetMouseButton(m_Window, glfwButton) == GLFW_PRESS;
}


CursorPosition Window::GetCursorPosition() const {
   CursorPosition position;
   glfwGetCursorPos(m_Window, &position.x, &position.y);
   return position;
}


double Window::ConsumeScrollDelta() {
   return std::exchange(m_ScrollDelta, 0.0);
}


GLFWwindow* Window::GetGlfwWindow() const {
   return m_Window;
}

}
