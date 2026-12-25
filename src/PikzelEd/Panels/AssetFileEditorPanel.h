#pragma once

#include "PikzelEd/DocumentFile.h"
#include "PikzelEd/Panels/AssetEditorPanel.h"

#include <filesystem>
#include <functional>
#include <string>

namespace Pikzel {

// An asset editor whose source is a file of its own, holding nothing but what is edited: the
// material, ragdoll and bone mask editors. (The clip viewer edits part of a model's import
// settings instead, and merges its part into whatever they are when applied.)
//
// This holds what those panels share so that applying never silently undoes a change made to the
// file outside the editor (see DocumentFile). A file that changed is loaded again, as an undo step,
// unless there are edits not applied: then applying them asks which to keep. If the file is
// deleted, applying writes it again.
class AssetFileEditorPanel : public AssetEditorPanel {
public:
   // kind is what the panel edits, for messages ("ragdoll").
   AssetFileEditorPanel(const char* kind, std::string name, const char* icon, ImGuiWindowFlags windowFlags, AssetDatabase& database, Toasts& toasts, CompileCallback onCompile);

   // Looks for changes made to the file outside the editor, for when it regains the focus. Not
   // while an edit is under way, as it may replace the edited copy.
   void CheckFile();

   // Asks first if the file was changed outside the editor, in which case nothing is applied yet.
   bool Apply() override;
   // Also true if the file is gone, even with no edits: this is then the only copy left.
   bool HasUnappliedEdits() const override;
   const std::string& GetAssetName() const override;

protected:
   // Reads the source into the saved and edited copies, starting the undo history again.
   virtual void Load() = 0;
   // Whether the edited copy differs from the saved one.
   virtual bool HasEdits() const = 0;
   // Parses text, the file's new contents, and returns what makes it the saved and edited copies, as
   // an undo step: undoing it brings back what was open, as edits not applied. It is not called if
   // the user must be asked first. Throws if text cannot be parsed.
   virtual std::function<void()> PrepareReload(const std::string& text) = 0;
   // The edited copy as the text of its file. Throws std::runtime_error if it cannot be saved.
   virtual std::string WriteEdits() const = 0;
   // Makes the edited copy the saved one, once it has been written.
   virtual void MarkApplied() = 0;

   // For Load: reads the source's file, giving its text to parse, and sets the name. Failures go in
   // m_Error.
   void LoadFile(const DocumentFile::Parse& parse);
   // Forgets the file, its name and any problem with it.
   void ResetFile();
   // Call at the start of OnImGui, after DrawUnappliedEditsPopup, as the answer may replace the
   // edited copy.
   void DrawFileQuestion();

   void SaveEdits(const AssetSource& source) final;

   // The name of the asset being edited, its file's stem.
   std::string m_Name;
   // What has become of its file.
   DocumentFile m_File;
   // Why it could not be read, if it could not.
   std::string m_Error;

private:
   // Checks the file for changes made outside the editor, and loads it again if there are some and
   // every edit has been applied.
   FileChange UpdateFromFile();
   // The part of applying that writes the file, whatever is in it now.
   bool ApplyToFile();

   const char* m_Kind;
   // Where the file was when last looked for, so that it can be written again if it is deleted.
   // Empty if what is shown has no file of its own.
   std::filesystem::path m_Path;
   // Whether the user is being asked about the file, and whether the popup is still to be opened.
   bool m_IsAskingAboutFile = false;
   bool m_IsFileQuestionRequested = false;
};

}
