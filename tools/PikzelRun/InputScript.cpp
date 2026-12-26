#include "PikzelRun/InputScript.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <format>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace Pikzel {

namespace {

constexpr std::string_view s_Whitespace = " \t\r";


// Takes the first word off the front of text. Empty if there are no more.
std::string_view
TakeWord(std::string_view& text) {
   const std::size_t start = std::min(text.find_first_not_of(s_Whitespace), text.size());
   const std::size_t end = std::min(text.find_first_of(s_Whitespace, start), text.size());
   const std::string_view word = text.substr(start, end - start);
   text.remove_prefix(end);
   return word;
}


template<typename T>
T
ParseNumber(const std::string_view text, const std::string_view what) {
   T value = {};
   const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
   if (error != std::errc() || end != text.data() + text.size()) {
      throw std::runtime_error(std::format("'{}' is not a valid {}", text, what));
   }
   return value;
}


float
ParseAmount(const std::string_view text, const std::string_view what) {
   const float value = ParseNumber<float>(text, what);
   if (!std::isfinite(value)) {
      throw std::runtime_error(std::format("'{}' is not a valid {}", text, what));
   }
   return value;
}


// "60" or "0-120", as the frames [first, second).
std::pair<int, int>
ParseFrames(const std::string_view text) {
   const std::size_t dash = text.find('-');
   const int start = ParseNumber<int>(text.substr(0, dash), "frame");
   if (dash == std::string_view::npos) {
      return {start, start + 1};
   }
   const int end = ParseNumber<int>(text.substr(dash + 1), "frame");
   if (end <= start) {
      throw std::runtime_error(std::format("'{}' holds no frames: a range does not include its last", text));
   }
   return {start, end};
}


template<typename T>
T
RequireControl(const std::optional<T> control, const std::string_view name, const std::string_view what) {
   if (!control) {
      throw std::runtime_error(std::format("'{}' is not the name of a {}", name, what));
   }
   return *control;
}

}


void
InputScript::AddLines(std::string_view text) {
   int lineNumber = 0;
   while (!text.empty()) {
      ++lineNumber;
      const std::size_t end = std::min(text.find('\n'), text.size());
      std::string_view line = text.substr(0, end);
      text.remove_prefix(std::min(end + 1, text.size()));

      line = line.substr(0, line.find('#'));
      if (line.find_first_not_of(s_Whitespace) == std::string_view::npos) {
         continue;
      }
      try {
         m_Actions.push_back(ParseLine(line));
      } catch (const std::exception& e) {
         throw std::runtime_error(std::format("line {}: {}", lineNumber, e.what()));
      }
   }
}


void
InputScript::AddKeyHold(const std::string_view text) {
   const std::size_t colon = text.find(':');
   if (colon == std::string_view::npos) {
      throw std::runtime_error(std::format("'{}' is not a key hold, such as W:0-120", text));
   }
   const std::string_view name = text.substr(0, colon);
   const auto [start, end] = ParseFrames(text.substr(colon + 1));
   m_Actions.push_back({.start = start, .end = end, .control = RequireControl(ParseKey(name), name, "key")});
}


InputScript::Action
InputScript::ParseLine(std::string_view line) {
   Action action;
   std::tie(action.start, action.end) = ParseFrames(TakeWord(line));

   const std::string_view kind = TakeWord(line);
   if (kind == "cursor") {
      const float x = ParseAmount(TakeWord(line), "cursor position");
      const float y = ParseAmount(TakeWord(line), "cursor position");
      action.control = CursorPosition{.x = x, .y = y};
   } else {
      const std::string_view name = TakeWord(line);
      if (kind == "key") {
         action.control = RequireControl(ParseKey(name), name, "key");
      } else if (kind == "mouseButton") {
         action.control = RequireControl(ParseMouseButton(name), name, "mouse button");
      } else if (kind == "mouseAxis") {
         const MouseAxis axis = RequireControl(ParseMouseAxis(name), name, "mouse axis");
         action.control = MouseMovement{.axis = axis, .amount = ParseAmount(TakeWord(line), "amount")};
      } else if (kind == "gamepadButton") {
         action.control = RequireControl(ParseGamepadButton(name), name, "gamepad button");
      } else if (kind == "gamepadAxis") {
         const GamepadAxis axis = RequireControl(ParseGamepadAxis(name), name, "gamepad axis");
         const float value = ParseAmount(TakeWord(line), "axis value");
         if (std::abs(value) > 1.0f) {
            throw std::runtime_error(std::format("{} is outside an axis's range, -1 to 1", value));
         }
         action.control = GamepadAxisValue{.axis = axis, .value = value};
      } else {
         throw std::runtime_error(std::format("'{}' is not a kind of control: key, mouseButton, mouseAxis, gamepadButton, gamepadAxis or cursor", kind));
      }
   }
   if (const std::string_view extra = TakeWord(line); !extra.empty()) {
      throw std::runtime_error(std::format("unexpected '{}'", extra));
   }
   return action;
}


InputFrame
InputScript::NextFrame() {
   struct Applier {
      InputFrame& input;
      CursorPosition& cursor;
      // Whether this is the action's first frame. It is what marks a press, so that a control let
      // go of and pressed again with no frame between is pressed twice.
      bool isStart = false;

      void operator()(const Key key) const {
         const auto index = static_cast<std::size_t>(key);
         input.keysDown.set(index);
         if (isStart) {
            input.keysPressed.set(index);
         }
      }
      void operator()(const MouseButton button) const {
         const auto index = static_cast<std::size_t>(button);
         input.mouseButtonsDown.set(index);
         if (isStart) {
            input.mouseButtonsPressed.set(index);
         }
      }
      void operator()(const MouseMovement& movement) const {
         switch (movement.axis) {
            case MouseAxis::MoveX:
               cursor.x += movement.amount;
               break;
            case MouseAxis::MoveY:
               // Up, where the cursor's own Y is down.
               cursor.y -= movement.amount;
               break;
            case MouseAxis::ScrollX:
               input.horizontalScroll += movement.amount;
               break;
            case MouseAxis::ScrollY:
               input.verticalScroll += movement.amount;
               break;
            case MouseAxis::Count:
               break;
         }
      }
      void operator()(const GamepadButton button) const {
         input.gamepads[0].buttons.set(static_cast<std::size_t>(button));
      }
      void operator()(const GamepadAxisValue& axis) const {
         input.gamepads[0].axes[static_cast<std::size_t>(axis.axis)] = axis.value;
      }
      void operator()(const CursorPosition& position) const {
         cursor = position;
      }
   };

   InputFrame input;
   for (const Action& action : m_Actions) {
      // A gamepad that is used at all is connected throughout, as a player's would be.
      if (std::holds_alternative<GamepadButton>(action.control) || std::holds_alternative<GamepadAxisValue>(action.control)) {
         input.gamepads[0].isConnected = true;
      }
      if (m_Frame >= action.start && m_Frame < action.end) {
         std::visit(Applier{.input = input, .cursor = m_Cursor, .isStart = m_Frame == action.start}, action.control);
      }
   }
   input.cursorPosition = m_Cursor;
   ++m_Frame;
   return input;
}


bool
InputScript::HasCursor() const {
   return std::ranges::any_of(m_Actions, [](const Action& action) {
      return std::holds_alternative<CursorPosition>(action.control);
   });
}

}
