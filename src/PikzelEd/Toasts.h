#pragma once

#include <imgui.h>

#include <string>
#include <vector>

namespace Pikzel {

enum class ToastKind {
   Info,
   Warning,
   Error,
};

// Short messages that appear over the viewport for a few seconds and fade away: for telling the
// user something worth knowing that needs no answer, such as that unsaved changes were recovered.
// A popup would make them stop and click; the console would leave it unnoticed.
//
// A toast is shown for s_ShowSeconds, then fades over s_FadeSeconds. One under the mouse stays,
// so it can be read to the end. Toasts are drawn with the window's draw list rather than as
// windows or items, so they never take the mouse from what is under them: clicking through one
// still picks in the viewport. Every toast is logged too, so that a message missed while looking
// elsewhere is still in the console.
//
// Times are ImGui's (ImGui::GetTime), which only advances while frames are drawn, so a toast
// shown while the editor is minimised is still there when it comes back.
class Toasts {
public:
   void Show(std::string message, ToastKind kind = ToastKind::Info);

   // Draws the toasts, the newest last, in a column from topLeft downwards, each no wider than
   // maxWidth (in screen coordinates). Forgets those that have faded.
   void Draw(ImVec2 topLeft, float maxWidth);

private:
   struct Toast {
      std::string message;
      ToastKind kind = ToastKind::Info;
      // When it was shown, or last under the mouse.
      double shownAt = 0.0;
   };

   static constexpr double s_ShowSeconds = 5.0;
   static constexpr double s_FadeSeconds = 1.0;
   // More than this at once would cover the viewport, so the oldest go early.
   static constexpr std::size_t s_MaxToasts = 5;

   std::vector<Toast> m_Toasts;
};

}
