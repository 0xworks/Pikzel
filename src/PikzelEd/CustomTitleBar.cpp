// The parts of CustomTitleBar that are the same on every platform: the window buttons, which are
// drawn with ImGui. The backends (CustomTitleBarWin32.cpp, CustomTitleBarNative.cpp) never call
// into ImGui.

#include "PikzelEd/CustomTitleBar.h"
#include "Pikzel/Platform/Window.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Theme.h"

#include <imgui.h>

#include <cmath>
#include <vector>

namespace Pikzel {

// The window's buttons, drawn as Windows draws them: as tall as the bar, a fixed width, flat until
// hovered, and the close button red when hovered. They are ImGui buttons, and act through the
// window. The maximize button is the exception on Windows: the operating system takes the mouse
// over it (see CustomTitleBarWin32.cpp), to show the snap layouts, and acts on its click itself,
// so only its hover is drawn from what the title bar reports. ImGui's button must then never act:
// ImGui can be left believing the mouse is still over it after it has moved on (see
// HandlesMaximizeClicks), and would take a click meant for its neighbour.
float
CustomTitleBar::DrawWindowButtons(TitleBarLayout& layout, const float right, const float top, const float height) {
   enum class Action {
      Minimize,
      Maximize,
      Close,
   };
   struct WindowButton {
      Action action;
      const char* id;
      const char* icon;
      ImVec4 hoveredColor;
      ImVec4 activeColor;
   };
   const bool isMaximized = m_Window.IsMaximized();
   std::vector<WindowButton> buttons;
   buttons.push_back({Action::Minimize, "##Minimize", PKZL_ICON_MINUS, Theme::Background3, Theme::Background4});
   if (m_Window.IsResizable()) {
      buttons.push_back({Action::Maximize, "##Maximize", isMaximized ? PKZL_ICON_COPY : PKZL_ICON_SQUARE, Theme::Background3, Theme::Background4});
   }
   buttons.push_back({Action::Close, "##Close", PKZL_ICON_X, Theme::CloseHovered, Theme::CloseActive});

   const ImVec2 size(46_lp, height);
   const float left = right - static_cast<float>(buttons.size()) * size.x;
   ImDrawList& drawList = *ImGui::GetWindowDrawList();
   for (size_t i = 0; i < buttons.size(); ++i) {
      const WindowButton& button = buttons[i];
      const ImVec2 min(left + static_cast<float>(i) * size.x, top);
      const ImVec2 max(min.x + size.x, min.y + size.y);
      ImGui::SetCursorScreenPos(min);
      const bool isClicked = ImGui::InvisibleButton(button.id, size);
      const bool isMaximizeButton = button.action == Action::Maximize;
      const bool isHovered = ImGui::IsItemHovered() || (isMaximizeButton && m_IsMaximizeHovered);
      if (ImGui::IsItemActive()) {
         drawList.AddRectFilled(min, max, ImGui::GetColorU32(button.activeColor));
      } else if (isHovered) {
         drawList.AddRectFilled(min, max, ImGui::GetColorU32(button.hoveredColor));
      }
      const ImVec2 iconSize = ImGui::CalcTextSize(button.icon);
      drawList.AddText(ImVec2(std::round(min.x + 0.5f * (size.x - iconSize.x)), std::round(min.y + 0.5f * (size.y - iconSize.y))), ImGui::GetColorU32(Theme::Text), button.icon);

      const TitleBarRect rect = {min.x, min.y, max.x, max.y};
      if (isMaximizeButton) {
         layout.maximizeButton = rect;
      } else {
         layout.interactive.push_back(rect);
      }
      if (!isClicked) {
         continue;
      }
      switch (button.action) {
         case Action::Minimize:
            m_Window.Minimize();
            break;
         case Action::Maximize:
            if (HandlesMaximizeClicks()) {
               break;
            }
            if (isMaximized) {
               m_Window.Restore();
            } else {
               m_Window.Maximize();
            }
            break;
         case Action::Close:
            m_Window.RequestClose();
            break;
      }
   }
   return left;
}

}
