#include "PikzelEd/Toasts.h"
#include "Pikzel/Core/Log.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Theme.h"

#include <algorithm>
#include <utility>

namespace Pikzel {

namespace {

const char*
GetIcon(const ToastKind kind) {
   switch (kind) {
      case ToastKind::Warning:
         return PKZL_ICON_WARNING;
      case ToastKind::Error:
         return PKZL_ICON_X_CIRCLE;
      case ToastKind::Info:
         break;
   }
   return PKZL_ICON_INFO;
}


ImVec4
GetColor(const ToastKind kind) {
   switch (kind) {
      case ToastKind::Warning:
         return Theme::Warning;
      case ToastKind::Error:
         return Theme::Error;
      case ToastKind::Info:
         break;
   }
   return Theme::Accent;
}

}


void
Toasts::Show(std::string message, const ToastKind kind, const bool isLogged) {
   if (isLogged) {
      switch (kind) {
         case ToastKind::Info:
            PKZL_LOG_INFO("{}", message);
            break;
         case ToastKind::Warning:
            PKZL_LOG_WARN("{}", message);
            break;
         case ToastKind::Error:
            PKZL_LOG_ERROR("{}", message);
            break;
      }
   }
   if (m_Toasts.size() == s_MaxToasts) {
      m_Toasts.erase(m_Toasts.begin());
   }
   m_Toasts.push_back({.message = std::move(message), .kind = kind});
}


// Each toast is a rounded box with a coloured bar down its left edge and an icon for its kind,
// then the message, wrapped to fit. Everything in it fades together.
void
Toasts::Draw(ImDrawList& drawList, const ImVec2 topLeft, const float maxWidth) {
   m_LastDrawnFrame = ImGui::GetFrameCount();
   const double now = ImGui::GetTime();
   std::erase_if(m_Toasts, [now](const Toast& toast) {
      return toast.shownAt && now - *toast.shownAt > s_ShowSeconds + s_FadeSeconds;
   });
   if (m_Toasts.empty()) {
      return;
   }

   const float padding = 8_lp;
   const float barWidth = 3_lp;
   const float spacing = 6_lp;
   const float rounding = 4_lp;
   const float iconWidth = ImGui::CalcTextSize(PKZL_ICON_INFO).x;
   const float textLeft = barWidth + padding + iconWidth + padding;
   const float wrapWidth = std::max(1.0f, maxWidth - textLeft - padding);

   ImVec2 position = topLeft;
   for (Toast& toast : m_Toasts) {
      const ImVec2 textSize = ImGui::CalcTextSize(toast.message.c_str(), nullptr, false, wrapWidth);
      const ImVec2 min = position;
      const ImVec2 max = {position.x + textLeft + textSize.x + padding, position.y + textSize.y + 2.0f * padding};
      if (!toast.shownAt || ImGui::IsMouseHoveringRect(min, max, false)) {
         toast.shownAt = now;
      }
      const double age = now - *toast.shownAt;
      const auto alpha = static_cast<float>(std::clamp(1.0 - (age - s_ShowSeconds) / s_FadeSeconds, 0.0, 1.0));

      const ImVec4 color = GetColor(toast.kind);
      drawList.AddRectFilled(min, max, ImGui::GetColorU32(Theme::WithAlpha(Theme::Background0, alpha)), rounding);
      drawList.AddRectFilled(min, {min.x + barWidth, max.y}, ImGui::GetColorU32(Theme::WithAlpha(color, alpha)), rounding, ImDrawFlags_RoundLeft);
      drawList.AddText({min.x + barWidth + padding, min.y + padding}, ImGui::GetColorU32(Theme::WithAlpha(color, alpha)), GetIcon(toast.kind));
      drawList.AddText(ImGui::GetFont(), ImGui::GetFontSize(), {min.x + textLeft, min.y + padding}, ImGui::GetColorU32(Theme::WithAlpha(Theme::Text, alpha)), toast.message.c_str(), nullptr, wrapWidth);

      position.y = max.y + spacing;
   }
}


bool
Toasts::IsDrawnThisFrame() const {
   return m_LastDrawnFrame == ImGui::GetFrameCount();
}

}
