#include "PikzelEd/Panels/AssetFileEditorPanel.h"
#include "Pikzel/Core/Filesystem.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/FileChangeControls.h"
#include "PikzelEd/Toasts.h"

#include <exception>
#include <format>
#include <utility>

namespace Pikzel {

AssetFileEditorPanel::AssetFileEditorPanel(const char* kind, std::string name, const char* icon, const ImGuiWindowFlags windowFlags, AssetDatabase& database, Toasts& toasts, CompileCallback onCompile)
: AssetEditorPanel(std::move(name), icon, windowFlags, database, toasts, std::move(onCompile))
, m_Kind(kind) {
}


void
AssetFileEditorPanel::ResetFile() {
   m_Error.clear();
   m_Name.clear();
   m_Path.clear();
   m_File = {};
   m_IsAskingAboutFile = false;
}


void
AssetFileEditorPanel::LoadFile(const DocumentFile::Parse& parse) {
   ResetFile();
   const AssetSource* source = m_Database.FindSource(m_Source);
   if (source == nullptr) {
      m_Error = std::format("The {}'s file no longer exists.", m_Kind);
      return;
   }
   m_Name = Filesystem::ToUtf8(source->path.stem());
   m_Path = m_Database.GetAssetsDirectory() / source->path;
   try {
      m_File.Load(m_Path, parse);
   } catch (const std::exception& e) {
      m_Error = e.what();
   }
}


// Called whether or not the panel is open, as closing one may keep the copy. Only what is new is
// told, as in GraphPanel::CheckFiles.
void
AssetFileEditorPanel::CheckFile() {
   if (m_Source.IsNull()) {
      return;
   }
   // A file that could not be read when it was opened may have been put right since.
   if (!m_Error.empty()) {
      Load();
      return;
   }
   if (m_Path.empty()) {
      return;
   }
   const FileChange previous = m_File.GetChange();
   if (const FileChange change = UpdateFromFile(); change != previous) {
      ShowFileChangeToast(m_Toasts, change, m_Kind, {&m_Name, 1});
   }
}


FileChange
AssetFileEditorPanel::UpdateFromFile() {
   // The source is found by id, so a file renamed or moved with its .meta is followed.
   if (const AssetSource* source = m_Database.FindSource(m_Source)) {
      m_Path = m_Database.GetAssetsDirectory() / source->path;
      m_Name = Filesystem::ToUtf8(source->path.stem());
   }
   std::function<void()> reload;
   const FileChange change = m_File.Check(m_Path, HasEdits(), [&](const std::string& text) {
      reload = PrepareReload(text);
   });
   if (change == FileChange::Reload) {
      reload();
   }
   return change;
}


void
AssetFileEditorPanel::DrawFileQuestion() {
   if (!m_IsAskingAboutFile) {
      return;
   }
   const FileChangeAnswer answer = DrawFileChangePopup(m_IsFileQuestionRequested, m_Name, m_File);
   if (answer == FileChangeAnswer::None) {
      return;
   }
   m_IsAskingAboutFile = false;
   if (answer == FileChangeAnswer::Overwrite) {
      ApplyToFile();
   } else if (answer == FileChangeAnswer::Load) {
      try {
         std::function<void()> reload;
         m_File.Load(m_Path, [&](const std::string& text) {
            reload = PrepareReload(text);
         });
         reload();
      } catch (const std::exception& e) {
         m_Toasts.Show(e.what(), ToastKind::Error);
      }
   }
}


// Checked here as well as when the editor regains the focus, as the file may have changed since.
bool
AssetFileEditorPanel::Apply() {
   if (!HasUnappliedEdits()) {
      return true;
   }
   switch (const FileChange change = UpdateFromFile()) {
      case FileChange::None:
      case FileChange::Missing:
         break;
      case FileChange::Reload:
         ShowFileChangeToast(m_Toasts, change, m_Kind, {&m_Name, 1});
         return true;
      case FileChange::Conflict:
      case FileChange::Unreadable:
         m_IsAskingAboutFile = true;
         m_IsFileQuestionRequested = true;
         // The popup is part of the panel's window, so that must be in view.
         SetOpen(true);
         ImGui::SetWindowFocus(GetTitle().c_str());
         return false;
   }
   return ApplyToFile();
}


bool
AssetFileEditorPanel::ApplyToFile() {
   if (m_Database.FindSource(m_Source) != nullptr) {
      return AssetEditorPanel::Apply();
   }
   // The file is gone from the project, so it is written where it was. It keeps its id if its .meta
   // is still there, and otherwise is given a new one.
   try {
      m_File.Write(m_Path, WriteEdits());
      MarkApplied();
      m_Source = m_Database.ReadOrCreateSourceId(m_Path);
   } catch (const std::exception& e) {
      m_Toasts.Show(std::format("The changes to '{}' were not applied: {}", m_Name, e.what()), ToastKind::Error);
      return false;
   }
   m_OnCompile(m_Source);
   return true;
}


bool
AssetFileEditorPanel::HasUnappliedEdits() const {
   return HasEdits() || m_File.GetChange() == FileChange::Missing;
}


const std::string&
AssetFileEditorPanel::GetAssetName() const {
   return m_Name;
}


void
AssetFileEditorPanel::SaveEdits(const AssetSource& source) {
   m_File.Write(m_Database.GetAssetsDirectory() / source.path, WriteEdits());
   MarkApplied();
}

}
