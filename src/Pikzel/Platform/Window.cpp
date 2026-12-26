#include "Pikzel/Platform/Window.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"

#if defined(_WIN32)
   #define GLFW_EXPOSE_NATIVE_WIN32
#elif defined(__linux__)
   #define GLFW_EXPOSE_NATIVE_X11
   #define GLFW_EXPOSE_NATIVE_WAYLAND
#endif
#define GLFW_INCLUDE_NONE // rendering uses no OpenGL, so do not require its headers
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include <algorithm>
#include <cstddef>
#include <format>
#include <optional>
#include <stdexcept>
#include <utility>

namespace Pikzel {

namespace {

// Number of live windows. GLFW is initialised when this goes from 0 to 1 and terminated
// when it returns to 0. Only touched on the main thread, so no synchronisation is needed.
int s_WindowCount = 0;


void
GlfwErrorCallback(const int error, const char* description) {
   PKZL_CORE_LOG_ERROR("GLFW error {}: {}", error, description);
}


// GLFW's key codes, like the engine's, are named after positions on a US layout (see Key).
std::optional<Key>
ToKey(const int glfwKey) {
   if (glfwKey >= GLFW_KEY_A && glfwKey <= GLFW_KEY_Z) {
      return static_cast<Key>(static_cast<int>(Key::A) + (glfwKey - GLFW_KEY_A));
   }
   if (glfwKey >= GLFW_KEY_0 && glfwKey <= GLFW_KEY_9) {
      return static_cast<Key>(static_cast<int>(Key::Digit0) + (glfwKey - GLFW_KEY_0));
   }
   if (glfwKey >= GLFW_KEY_F1 && glfwKey <= GLFW_KEY_F12) {
      return static_cast<Key>(static_cast<int>(Key::F1) + (glfwKey - GLFW_KEY_F1));
   }
   if (glfwKey >= GLFW_KEY_KP_0 && glfwKey <= GLFW_KEY_KP_9) {
      return static_cast<Key>(static_cast<int>(Key::Keypad0) + (glfwKey - GLFW_KEY_KP_0));
   }
   switch (glfwKey) {
      case GLFW_KEY_SPACE:
         return Key::Space;
      case GLFW_KEY_ENTER:
         return Key::Enter;
      case GLFW_KEY_ESCAPE:
         return Key::Escape;
      case GLFW_KEY_TAB:
         return Key::Tab;
      case GLFW_KEY_BACKSPACE:
         return Key::Backspace;
      case GLFW_KEY_INSERT:
         return Key::Insert;
      case GLFW_KEY_DELETE:
         return Key::Delete;
      case GLFW_KEY_LEFT:
         return Key::Left;
      case GLFW_KEY_RIGHT:
         return Key::Right;
      case GLFW_KEY_UP:
         return Key::Up;
      case GLFW_KEY_DOWN:
         return Key::Down;
      case GLFW_KEY_PAGE_UP:
         return Key::PageUp;
      case GLFW_KEY_PAGE_DOWN:
         return Key::PageDown;
      case GLFW_KEY_HOME:
         return Key::Home;
      case GLFW_KEY_END:
         return Key::End;
      case GLFW_KEY_LEFT_SHIFT:
         return Key::LeftShift;
      case GLFW_KEY_RIGHT_SHIFT:
         return Key::RightShift;
      case GLFW_KEY_LEFT_CONTROL:
         return Key::LeftControl;
      case GLFW_KEY_RIGHT_CONTROL:
         return Key::RightControl;
      case GLFW_KEY_LEFT_ALT:
         return Key::LeftAlt;
      case GLFW_KEY_RIGHT_ALT:
         return Key::RightAlt;
      case GLFW_KEY_LEFT_SUPER:
         return Key::LeftSuper;
      case GLFW_KEY_RIGHT_SUPER:
         return Key::RightSuper;
      case GLFW_KEY_GRAVE_ACCENT:
         return Key::Grave;
      case GLFW_KEY_MINUS:
         return Key::Minus;
      case GLFW_KEY_EQUAL:
         return Key::Equal;
      case GLFW_KEY_LEFT_BRACKET:
         return Key::LeftBracket;
      case GLFW_KEY_RIGHT_BRACKET:
         return Key::RightBracket;
      case GLFW_KEY_BACKSLASH:
         return Key::Backslash;
      case GLFW_KEY_SEMICOLON:
         return Key::Semicolon;
      case GLFW_KEY_APOSTROPHE:
         return Key::Apostrophe;
      case GLFW_KEY_COMMA:
         return Key::Comma;
      case GLFW_KEY_PERIOD:
         return Key::Period;
      case GLFW_KEY_SLASH:
         return Key::Slash;
      case GLFW_KEY_CAPS_LOCK:
         return Key::CapsLock;
      case GLFW_KEY_SCROLL_LOCK:
         return Key::ScrollLock;
      case GLFW_KEY_NUM_LOCK:
         return Key::NumLock;
      case GLFW_KEY_PRINT_SCREEN:
         return Key::PrintScreen;
      case GLFW_KEY_PAUSE:
         return Key::Pause;
      case GLFW_KEY_MENU:
         return Key::Menu;
      case GLFW_KEY_KP_DECIMAL:
         return Key::KeypadDecimal;
      case GLFW_KEY_KP_DIVIDE:
         return Key::KeypadDivide;
      case GLFW_KEY_KP_MULTIPLY:
         return Key::KeypadMultiply;
      case GLFW_KEY_KP_SUBTRACT:
         return Key::KeypadSubtract;
      case GLFW_KEY_KP_ADD:
         return Key::KeypadAdd;
      case GLFW_KEY_KP_ENTER:
         return Key::KeypadEnter;
      default:
         return std::nullopt;
   }
}


// GLFW numbers mouse buttons from 0 (left), 1 (right), 2 (middle), and then the extra buttons,
// which the engine's enumeration lists in the same order.
std::optional<MouseButton>
ToMouseButton(const int glfwButton) {
   if (glfwButton >= 0 && glfwButton < static_cast<int>(MouseButtonCount)) {
      return static_cast<MouseButton>(glfwButton);
   }
   return std::nullopt;
}


InputFrame&
GetInput(GLFWwindow* glfwWindow) {
   return *static_cast<InputFrame*>(glfwGetWindowUserPointer(glfwWindow));
}


// GLFW maps every gamepad it recognises (from the SDL_GameControllerDB mappings built into it)
// to one Xbox-style layout, so GamepadButton and GamepadAxis follow GLFW's order exactly. Joysticks
// it does not recognise as gamepads read as disconnected.
static_assert(GamepadButtonCount == GLFW_GAMEPAD_BUTTON_LAST + 1);
static_assert(GamepadAxisCount == GLFW_GAMEPAD_AXIS_LAST + 1);

GamepadState
ReadGamepad(const int joystick) {
   GamepadState gamepad;
   GLFWgamepadstate glfwState;
   if (!glfwGetGamepadState(joystick, &glfwState)) {
      return gamepad;
   }
   gamepad.isConnected = true;
   for (size_t i = 0; i < GamepadButtonCount; ++i) {
      gamepad.buttons[i] = glfwState.buttons[i] == GLFW_PRESS;
   }
   for (size_t i = 0; i < GamepadAxisCount; ++i) {
      gamepad.axes[i] = glfwState.axes[i];
   }
   // GLFW's sticks have +Y down and its triggers rest at -1: see GamepadAxis for the engine's
   // conventions.
   for (const GamepadAxis axis : {GamepadAxis::LeftY, GamepadAxis::RightY}) {
      gamepad.axes[static_cast<size_t>(axis)] *= -1.0f;
   }
   for (const GamepadAxis axis : {GamepadAxis::LeftTrigger, GamepadAxis::RightTrigger}) {
      float& value = gamepad.axes[static_cast<size_t>(axis)];
      value = 0.5f * (value + 1.0f);
   }
   return gamepad;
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
   glfwWindowHint(GLFW_VISIBLE, settings.isVisible ? GLFW_TRUE : GLFW_FALSE);

   // Full screen takes the monitor's current video mode. Asking GLFW for exactly that mode, colour
   // depth and refresh rate included, makes it keep the mode rather than switch to one of the same
   // size, so going full screen, and leaving it with Alt+Tab, is instant.
   GLFWmonitor* monitor = settings.isFullscreen ? glfwGetPrimaryMonitor() : nullptr;
   int width = static_cast<int>(settings.width);
   int height = static_cast<int>(settings.height);
   if (monitor) {
      // The window to go back to if the program leaves full screen (SetFullscreen). GLFW scales a
      // new window to the monitor itself (GLFW_SCALE_TO_MONITOR), but not one it is given the size
      // of later, so the scale is applied here, where window sizes are in pixels (see
      // WindowSettings::isScaledToMonitor).
      float scale = 1.0f;
      const int platform = glfwGetPlatform();
      if (settings.isScaledToMonitor && (platform == GLFW_PLATFORM_WIN32 || platform == GLFW_PLATFORM_X11)) {
         glfwGetMonitorContentScale(monitor, &scale, nullptr);
      }
      int workX = 0;
      int workY = 0;
      int workWidth = 0;
      int workHeight = 0;
      glfwGetMonitorWorkarea(monitor, &workX, &workY, &workWidth, &workHeight);
      m_WindowedPlacement.width = static_cast<int>(static_cast<float>(width) * scale);
      m_WindowedPlacement.height = static_cast<int>(static_cast<float>(height) * scale);
      m_WindowedPlacement.x = workX + std::max(0, (workWidth - m_WindowedPlacement.width) / 2);
      m_WindowedPlacement.y = workY + std::max(0, (workHeight - m_WindowedPlacement.height) / 2);
      m_WindowedPlacement.isMaximized = settings.isMaximized;

      const GLFWvidmode* mode = glfwGetVideoMode(monitor);
      glfwWindowHint(GLFW_RED_BITS, mode->redBits);
      glfwWindowHint(GLFW_GREEN_BITS, mode->greenBits);
      glfwWindowHint(GLFW_BLUE_BITS, mode->blueBits);
      glfwWindowHint(GLFW_REFRESH_RATE, mode->refreshRate);
      width = mode->width;
      height = mode->height;
   }

   m_Window = glfwCreateWindow(width, height, settings.title.c_str(), monitor, nullptr);
   if (!m_Window) {
      if (s_WindowCount == 0) {
         glfwTerminate();
      }
      throw std::runtime_error(std::format("Failed to create window '{}'", settings.title));
   }

   // GLFW callbacks receive the GLFW window; the user pointer leads back to the frame of input
   // being collected. Window cannot be moved, so the pointer stays valid for the GLFW window's
   // lifetime.
   //
   // Programs that use Dear ImGui install its GLFW callbacks after these, and it calls these
   // from its own, so both see every event.
   glfwSetWindowUserPointer(m_Window, &m_Input);
   glfwSetKeyCallback(m_Window, [](GLFWwindow* glfwWindow, const int glfwKey, int /*scancode*/, const int action, int /*mods*/) {
      // Repeats, sent while a key is held, change nothing: the key is already down.
      const std::optional<Key> key = ToKey(glfwKey);
      if (!key || action == GLFW_REPEAT) {
         return;
      }
      InputFrame& input = GetInput(glfwWindow);
      const auto index = static_cast<size_t>(*key);
      input.keysDown[index] = action == GLFW_PRESS;
      if (action == GLFW_PRESS) {
         input.keysPressed[index] = true;
      }
   });
   glfwSetMouseButtonCallback(m_Window, [](GLFWwindow* glfwWindow, const int glfwButton, const int action, int /*mods*/) {
      const std::optional<MouseButton> button = ToMouseButton(glfwButton);
      if (!button) {
         return;
      }
      InputFrame& input = GetInput(glfwWindow);
      const auto index = static_cast<size_t>(*button);
      input.mouseButtonsDown[index] = action == GLFW_PRESS;
      if (action == GLFW_PRESS) {
         input.mouseButtonsPressed[index] = true;
      }
   });
   glfwSetCursorPosCallback(m_Window, [](GLFWwindow* glfwWindow, const double x, const double y) {
      GetInput(glfwWindow).cursorPosition = {x, y};
   });
   glfwSetScrollCallback(m_Window, [](GLFWwindow* glfwWindow, const double xOffset, const double yOffset) {
      InputFrame& input = GetInput(glfwWindow);
      input.horizontalScroll += xOffset;
      input.verticalScroll += yOffset;
   });
   glfwSetCharCallback(m_Window, [](GLFWwindow* glfwWindow, const unsigned int codepoint) {
      GetInput(glfwWindow).text.push_back(static_cast<char32_t>(codepoint));
   });
   glfwSetWindowFocusCallback(m_Window, [](GLFWwindow* glfwWindow, const int isFocused) {
      if (!isFocused) {
         InputFrame& input = GetInput(glfwWindow);
         input.keysDown.reset();
         input.mouseButtonsDown.reset();
      }
   });
   // The cursor callback only reports movement, so start from where the cursor is now.
   glfwGetCursorPos(m_Window, &m_Input.cursorPosition.x, &m_Input.cursorPosition.y);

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


void
Window::PollEvents() {
   PKZL_PROFILE_FUNCTION();
   glfwPollEvents();
}


void
Window::WaitEvents() {
   glfwWaitEvents();
}


void
Window::WaitEvents(const std::chrono::duration<double> timeout) {
   glfwWaitEventsTimeout(timeout.count());
}


bool
Window::ShouldClose() const {
   return glfwWindowShouldClose(m_Window);
}


void
Window::RequestClose() {
   glfwSetWindowShouldClose(m_Window, GLFW_TRUE);
}


void
Window::CancelClose() {
   glfwSetWindowShouldClose(m_Window, GLFW_FALSE);
}


void
Window::Minimize() {
   glfwIconifyWindow(m_Window);
}


void
Window::Maximize() {
   glfwMaximizeWindow(m_Window);
}


void
Window::Restore() {
   glfwRestoreWindow(m_Window);
}


bool
Window::IsMaximized() const {
   return glfwGetWindowAttrib(m_Window, GLFW_MAXIMIZED) == GLFW_TRUE;
}


void
Window::SetFullscreen(const bool isFullscreen) {
   if (isFullscreen == IsFullscreen()) {
      return;
   }
   if (isFullscreen) {
      // A maximized window is restored first, so that the size remembered is the one it goes back
      // to when it is un-maximized later, not the maximized one.
      m_WindowedPlacement.isMaximized = IsMaximized();
      if (m_WindowedPlacement.isMaximized) {
         glfwRestoreWindow(m_Window);
      }
      glfwGetWindowPos(m_Window, &m_WindowedPlacement.x, &m_WindowedPlacement.y);
      glfwGetWindowSize(m_Window, &m_WindowedPlacement.width, &m_WindowedPlacement.height);
      // The monitor's current mode, as when opened full screen, so the display does not switch.
      GLFWmonitor* monitor = glfwGetPrimaryMonitor();
      const GLFWvidmode* mode = glfwGetVideoMode(monitor);
      glfwSetWindowMonitor(m_Window, monitor, 0, 0, mode->width, mode->height, mode->refreshRate);
   } else {
      const WindowedPlacement& placement = m_WindowedPlacement;
      glfwSetWindowMonitor(m_Window, nullptr, placement.x, placement.y, placement.width, placement.height, GLFW_DONT_CARE);
      if (placement.isMaximized) {
         glfwMaximizeWindow(m_Window);
      }
   }
}


bool
Window::IsFullscreen() const {
   return glfwGetWindowMonitor(m_Window) != nullptr;
}


void
Window::Show() {
   glfwShowWindow(m_Window);
}


bool
Window::IsResizable() const {
   return glfwGetWindowAttrib(m_Window, GLFW_RESIZABLE) == GLFW_TRUE;
}


void
Window::SetTitle(const std::string& title) {
   glfwSetWindowTitle(m_Window, title.c_str());
}


FramebufferSize
Window::GetFramebufferSize() const {
   int width = 0;
   int height = 0;
   glfwGetFramebufferSize(m_Window, &width, &height);
   return {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
}


WindowSize
Window::GetSize() const {
   int width = 0;
   int height = 0;
   glfwGetWindowSize(m_Window, &width, &height);
   return {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
}


float
Window::GetContentScale() const {
   float xScale = 1.0f;
   float yScale = 1.0f;
   glfwGetWindowContentScale(m_Window, &xScale, &yScale);
   return xScale;
}


bool
Window::IsMinimized() const {
   const auto size = GetFramebufferSize();
   return size.width == 0 || size.height == 0;
}


bool
Window::IsFocused() const {
   return glfwGetWindowAttrib(m_Window, GLFW_FOCUSED) == GLFW_TRUE;
}


NativeWindowHandle
Window::GetNativeHandle() const {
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


InputFrame
Window::ConsumeInputFrame() {
   for (size_t i = 0; i < MaxGamepads; ++i) {
      m_Input.gamepads[i] = ReadGamepad(GLFW_JOYSTICK_1 + static_cast<int>(i));
   }
   InputFrame frame = m_Input;
   m_Input.keysPressed.reset();
   m_Input.mouseButtonsPressed.reset();
   m_Input.verticalScroll = 0.0;
   m_Input.horizontalScroll = 0.0;
   m_Input.text.clear();
   return frame;
}


void
Window::SetCursorMode(const CursorMode mode) {
   const bool isCaptured = mode == CursorMode::Captured;
   glfwSetInputMode(m_Window, GLFW_CURSOR, isCaptured ? GLFW_CURSOR_DISABLED : GLFW_CURSOR_NORMAL);
   if (glfwRawMouseMotionSupported()) {
      glfwSetInputMode(m_Window, GLFW_RAW_MOUSE_MOTION, isCaptured ? GLFW_TRUE : GLFW_FALSE);
   }
}


CursorMode
Window::GetCursorMode() const {
   return glfwGetInputMode(m_Window, GLFW_CURSOR) == GLFW_CURSOR_DISABLED ? CursorMode::Captured : CursorMode::Normal;
}


GLFWwindow*
Window::GetGlfwWindow() const {
   return m_Window;
}

}
