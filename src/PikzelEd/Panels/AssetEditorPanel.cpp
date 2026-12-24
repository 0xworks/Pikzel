#include "PikzelEd/Panels/AssetEditorPanel.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/Toasts.h"
#include "PikzelImGui/Scoped.h"

#include <exception>
#include <format>
#include <stdexcept>
#include <utility>

namespace Pikzel {

namespace {

constexpr const char* s_UnappliedEditsPopup = "Changes Not Applied";

}


AssetEditorPanel::AssetEditorPanel(std::string name, const char* icon, const ImGuiWindowFlags windowFlags, AssetDatabase& database, Toasts& toasts, CompileCallback onCompile)
: Panel(std::move(name), icon, windowFlags)
, m_Database(database)
, m_Toasts(toasts)
, m_OnCompile(std::move(onCompile)) {
}


bool
AssetEditorPanel::Apply() {
   if (!HasUnappliedEdits()) {
      return true;
   }
   try {
      const AssetSource* source = m_Database.FindSource(m_Source);
      if (source == nullptr) {
         throw std::runtime_error("its file is no longer in the project.");
      }
      if (m_Database.IsCompiling(m_Source)) {
         throw std::runtime_error("it is being compiled. Apply them again once that is done.");
      }
      SaveEdits(*source);
   } catch (const std::exception& e) {
      m_Toasts.Show(std::format("The changes to '{}' were not applied: {}", GetAssetName(), e.what()), ToastKind::Error);
      return false;
   }
   m_OnCompile(m_Source);
   return true;
}


void
AssetEditorPanel::LeaveAsset(std::function<void()> leave) {
   if (!HasUnappliedEdits()) {
      leave();
      return;
   }
   m_PendingLeave = std::move(leave);
   m_IsPopupRequested = true;
   // The popup is part of the panel's window, so that must be in view.
   SetOpen(true);
   ImGui::SetWindowFocus(GetTitle().c_str());
}


// The popup is opened once, rather than whenever it is found closed: ImGui shows one such popup at
// a time, and if the editor opens its own over it (the window's close button works while this one
// is up), that takes over, and this one counts as cancelled.
void
AssetEditorPanel::DrawUnappliedEditsPopup() {
   if (std::exchange(m_IsPopupRequested, false)) {
      ImGui::OpenPopup(s_UnappliedEditsPopup);
   }
   if (!ImGui::BeginPopupModal(s_UnappliedEditsPopup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
      if (!ImGui::IsPopupOpen(s_UnappliedEditsPopup)) {
         m_PendingLeave = nullptr;
      }
      return;
   }
   ImGui::TextUnformatted(std::format("'{}' has changes that have not been applied.", GetAssetName()).c_str());
   ImGui::Spacing();
   // Taken out before it runs, as it replaces what is being edited.
   const auto leave = [this] {
      if (const std::function<void()> pending = std::exchange(m_PendingLeave, nullptr)) {
         pending();
      }
   };
   const bool isBeingCompiled = m_Database.IsCompiling(m_Source);
   {
      const ScopedDisabled disabled(isBeingCompiled);
      if (ImGui::Button("Apply")) {
         ImGui::CloseCurrentPopup();
         if (Apply()) {
            leave();
         }
      }
   }
   if (isBeingCompiled && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
      ImGui::SetTooltip("It is being compiled. The changes can be applied once that is done.");
   }
   ImGui::SameLine();
   if (ImGui::Button("Discard")) {
      ImGui::CloseCurrentPopup();
      leave();
   }
   ImGui::SameLine();
   if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      ImGui::CloseCurrentPopup();
      m_PendingLeave = nullptr;
   }
   ImGui::EndPopup();
}

}
