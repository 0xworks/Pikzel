#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "PikzelEd/Panels/Panel.h"

#include <imgui.h>

#include <functional>
#include <string>

namespace Pikzel {

class AssetDatabase;
class Toasts;
struct AssetSource;

// A panel that edits a copy of an asset's source, which reaches its file, and the scene, only when
// applied: the material, ragdoll and bone mask editors, and the clip viewer.
//
// This holds what those panels must agree on so that edits not applied are never lost without the
// user choosing to: applying them, and asking about them (Apply, Discard or Cancel) before the
// panel turns to another asset or stops editing. The editor asks about them itself, along with
// every other unsaved document, before it closes (see Editor::GetUnsavedDocuments).
//
// Everything else that happens to the asset leaves the edits alone. If its file is recompiled,
// renamed or deleted they stay in the panel; with the file gone they cannot be applied, which
// Apply says, but they can still be discarded. The editors of files of their own go further: they
// write a deleted file again, and ask before writing over one changed outside the editor (see
// AssetFileEditorPanel).
class AssetEditorPanel : public Panel {
public:
   using CompileCallback = std::function<void(AssetId)>;

   // Applying asks for the source to be compiled through onCompile, and shows failures in toasts.
   AssetEditorPanel(std::string name, const char* icon, ImGuiWindowFlags windowFlags, AssetDatabase& database, Toasts& toasts, CompileCallback onCompile);

   // Whether the copy differs from what was last saved.
   virtual bool HasUnappliedEdits() const = 0;
   // The name of the asset being edited, for asking about it.
   virtual const std::string& GetAssetName() const = 0;

   // Saves the edits and has the source compiled. Returns whether nothing is left unapplied. If
   // the edits cannot be saved, they are kept, and a toast says why. The source cannot be saved
   // while it is being compiled, as its files are being read.
   virtual bool Apply();

protected:
   // Writes the edits to source, and counts them as saved. Throws std::runtime_error, leaving them
   // unapplied, if it cannot.
   virtual void SaveEdits(const AssetSource& source) = 0;

   // Runs leave, which replaces or drops the edited copy: at once if everything is applied, and
   // otherwise once the user has said to apply or discard the edits, opening the panel to ask. Not
   // at all if they cancel, or the edits cannot be applied.
   void LeaveAsset(std::function<void()> leave);
   // Asks about the edits while LeaveAsset waits for an answer. Call it first in OnImGui, before
   // anything of the edited copy is drawn, as the answer may replace it.
   void DrawUnappliedEditsPopup();

   AssetDatabase& m_Database;
   // The source being edited, or null for none.
   AssetId m_Source;
   Toasts& m_Toasts;
   CompileCallback m_OnCompile;

private:
   // What LeaveAsset was given, while the user is being asked.
   std::function<void()> m_PendingLeave;
   bool m_IsPopupRequested = false;
};

}
