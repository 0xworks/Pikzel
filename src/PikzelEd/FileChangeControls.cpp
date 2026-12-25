#include "PikzelEd/FileChangeControls.h"
#include "PikzelEd/Toasts.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"

#include <imgui.h>

#include <format>
#include <utility>

namespace Pikzel {

// Opened once, rather than whenever it is found closed, for the same reason as the popup of
// AssetEditorPanel::DrawUnappliedEditsPopup: ImGui shows one such popup at a time.
FileChangeAnswer
DrawFileChangePopup(bool& isRequested, const std::string& name, const DocumentFile& file) {
   static constexpr const char* popup = "File Changed";
   if (std::exchange(isRequested, false)) {
      ImGui::OpenPopup(popup);
   }
   if (!ImGui::BeginPopupModal(popup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
      return ImGui::IsPopupOpen(popup) ? FileChangeAnswer::None : FileChangeAnswer::Cancel;
   }
   const bool isUnreadable = file.GetChange() == FileChange::Unreadable;
   if (isUnreadable) {
      ImGui::TextUnformatted(std::format("The file of '{}' was changed outside the editor, and cannot be read:", name).c_str());
      ImGui::TextUnformatted(file.GetProblem().c_str());
      ImGui::TextUnformatted("Overwriting it replaces it with what is open here.");
   } else {
      ImGui::TextUnformatted(std::format("The file of '{}' was changed outside the editor, and there are unsaved changes to it here.", name).c_str());
      ImGui::TextUnformatted("Which should be kept?");
   }
   ImGui::Spacing();
   FileChangeAnswer answer = FileChangeAnswer::None;
   if (ImGui::Button("Overwrite File")) {
      answer = FileChangeAnswer::Overwrite;
   }
   ImGui::SetItemTooltip("Save what is open here over the file. What was changed in the file is lost.");
   if (!isUnreadable) {
      ImGui::SameLine();
      if (ImGui::Button("Load File")) {
         answer = FileChangeAnswer::Load;
      }
      ImGui::SetItemTooltip("Replace what is open here with the file. Undo brings the changes made here back.");
   }
   ImGui::SameLine();
   if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      answer = FileChangeAnswer::Cancel;
   }
   if (answer != FileChangeAnswer::None) {
      ImGui::CloseCurrentPopup();
   }
   ImGui::EndPopup();
   return answer;
}


std::string
DescribeFileChange(const DocumentFile& file) {
   switch (file.GetChange()) {
      case FileChange::None:
      case FileChange::Reload:
         break;
      case FileChange::Conflict:
         return "The file was changed outside the editor. Saving the changes made here asks which to keep.";
      case FileChange::Missing:
         return "The file has been deleted or moved. Saving writes it again.";
      case FileChange::Unreadable:
         return std::format("The file was changed outside the editor, and cannot be read. Saving asks before replacing it. {}", file.GetProblem());
   }
   return {};
}


void
DrawFileChangeNotice(const DocumentFile& file) {
   if (const std::string notice = DescribeFileChange(file); !notice.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextWrapped("%s", std::format("{} {}", PKZL_ICON_WARNING, notice).c_str());
   }
}


void
ShowFileChangeToast(Toasts& toasts, const FileChange change, const char* kind, const std::span<const std::string> names) {
   if (names.empty()) {
      return;
   }
   const std::string subject = names.size() == 1 ? std::format("{} '{}'", kind, names.front()) : std::format("{} {}s", names.size(), kind);
   switch (change) {
      case FileChange::None:
         break;
      case FileChange::Reload:
         toasts.Show(std::format("Loaded again, as changed outside the editor: {}. Undo goes back to what was open.", subject));
         break;
      case FileChange::Conflict:
         toasts.Show(std::format("Changed outside the editor, with unsaved changes here: {}. Saving asks which to keep.", subject), ToastKind::Warning);
         break;
      case FileChange::Missing:
         toasts.Show(std::format("Deleted or moved, but still open here: {}. Saving writes the file again.", subject), ToastKind::Warning);
         break;
      case FileChange::Unreadable:
         toasts.Show(std::format("Changed outside the editor, and cannot be read: {}. What is open here is kept, and saving asks before replacing the file.", subject), ToastKind::Warning);
         break;
   }
}

}
