#include "PikzelEd/Panels/Panel.h"
#include "PikzelImGui/Scoped.h"

#include <format>
#include <optional>
#include <utility>

namespace Pikzel {

Panel::Panel(std::string name, const char* icon, const ImGuiWindowFlags windowFlags, const bool isPadded)
: m_Name(std::move(name))
, m_Title(std::format("{} {}###{}", icon, m_Name, m_Name))
, m_WindowFlags(windowFlags)
, m_IsPadded(isPadded) {}


void
Panel::Draw(EditorContext& context) {
   m_IsFocused = false;
   if (!m_IsOpen) {
      return;
   }

   // Window padding is read when the window begins, so it is pushed just around Begin, and
   // does not leak into the contents.
   //
   // ImGui::End must be called whatever Begin returns; Begin returns false when the window is
   // collapsed or hidden behind another tab, and then there is nothing to draw.
   bool isVisible = false;
   {
      std::optional<ScopedStyle> padding;
      if (!m_IsPadded) {
         padding.emplace(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
      }
      isVisible = ImGui::Begin(m_Title.c_str(), &m_IsOpen, m_WindowFlags);
   }
   if (isVisible) {
      OnImGui(context);
      m_IsFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
   }
   ImGui::End();
}


void
Panel::DrawContents(EditorContext& context) {
   OnImGui(context);
}


void
Panel::Render(CommandList&, uint32_t) {}


void
Panel::InvalidateAssets(std::span<const AssetId>) {}


const std::string&
Panel::GetName() const {
   return m_Name;
}


const std::string&
Panel::GetTitle() const {
   return m_Title;
}


bool
Panel::IsOpen() const {
   return m_IsOpen;
}


void
Panel::SetOpen(const bool isOpen) {
   m_IsOpen = isOpen;
}


bool
Panel::IsFocused() const {
   return m_IsFocused;
}


bool
Panel::IsOpenByDefault() const {
   return m_IsOpenByDefault;
}


void
Panel::SetOpenByDefault(const bool isOpen) {
   m_IsOpenByDefault = isOpen;
   m_IsOpen = isOpen;
}

}
