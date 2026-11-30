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
// still picks in the viewport. Toasts are logged too, so that a message missed while looking
// elsewhere is still in the console.
//
// What goes in a toast: what the user would otherwise miss. The outcome of work in the background
// (a script build failing, assets changed outside the editor being compiled), something that
// changed the scene without the user doing it (prefab instances following their prefab), why
// something the user just tried did not happen (saving while playing), and problems found when
// the project opens. Not progress, which the menu bar's status shows, nor the routine result of
// an explicit action (a scene opened or saved), which the panels and title bar already show. A
// toast that summarises problems points to the console for the details, rather than repeating
// them.
//
// Times are ImGui's (ImGui::GetTime), which only advances while frames are drawn, so a toast
// shown while the editor is minimised is still there when it comes back.
class Toasts {
public:
   // isLogged is false for a message whose content the console has already, such as a summary of
   // errors just logged one by one, so that it is not there twice.
   void Show(std::string message, ToastKind kind = ToastKind::Info, bool isLogged = true);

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
