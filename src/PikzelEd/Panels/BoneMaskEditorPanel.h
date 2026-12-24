#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "PikzelAssetPipeline/BoneMaskFile.h"
#include "PikzelEd/HistoryControls.h"
#include "PikzelEd/Panels/AssetEditorPanel.h"
#include "PikzelEd/SnapshotHistory.h"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace Pikzel {

class AssetDatabase;
class Toasts;

// Edits a bone mask file (.pkmask, see PikzelAssetPipeline/BoneMaskFile.h): a weight for each joint of the
// skeleton the mask is authored against, listed as a tree. A mask is started with New Bone Mask,
// on a skeleton's menu in the asset browser or on the browser's own menu; double-clicking one
// opens it here.
//
// As in the material editor (see MaterialEditorPanel), the mask being edited is a copy, saved to
// its file and compiled only when applied, and Revert goes back to the saved one. The copy has an
// undo history of its own (see SnapshotHistory), which Ctrl+Z and Ctrl+Y step through while the
// panel has the focus. Opening another
// mask with changes not applied asks what to do with them (see AssetEditorPanel). Changes made to
// the file elsewhere while it is open are not picked up until it is opened again.
//
// A mask names its joints rather than belonging to one skeleton, so it works on any skeleton with
// joints of the same names. The skeleton it is authored against only decides which joints are
// listed; dragging another skeleton onto it lists that one's instead. Joints the mask weights that
// the skeleton does not have are kept, as they may be meant for another skeleton of the rig.
class BoneMaskEditorPanel final : public AssetEditorPanel {
public:
   // A joint of the skeleton the mask is edited against.
   struct MaskJoint {
      std::string name;
      uint32_t depth = 0;
      // The index of its parent among the mask's joints, or -1 for a root.
      int32_t parent = -1;
   };

   BoneMaskEditorPanel(AssetDatabase& database, Toasts& toasts, CompileCallback onCompile);

   // Edits the bone mask file with this source id, and opens the panel. If another has edits not
   // applied, the panel asks about them first.
   void Open(AssetId source);

   // Forgets the skeleton's joints, which a recompile may have changed.
   void InvalidateAssets(std::span<const AssetId> ids) override;

   bool HasUnappliedEdits() const override;
   const std::string& GetAssetName() const override;

protected:
   void OnImGui(EditorContext& context) override;
   void SaveEdits(const AssetSource& source) override;

private:
   void Load();
   void DrawHeader();
   void DrawWeights();
   // Reads the joints of the skeleton into m_Joints, unless they are already there.
   void LoadJoints(AssetId skeleton);
   // Records the edited mask as an undo step, if it changed and no edit is under way.
   void RecordEdit();
   void Undo();
   void Redo();
   void OnHistoryAction(HistoryAction action);

   // The name of the mask being edited, its file's stem.
   std::string m_Name;
   // The mask as being edited, and as saved.
   BoneMaskSource m_Edited;
   BoneMaskSource m_Saved;
   // Why the mask could not be read, if it could not.
   std::string m_Error;
   bool m_IsApplyRequested = false;
   // The edited mask's undo history (see SnapshotHistory), and the name of the step the next
   // RecordEdit records, if a button gave it one this frame.
   SnapshotHistory<BoneMaskSource> m_History;
   std::string m_EditDescription;

   // The joints of the skeleton the mask is edited against, and which skeleton they are of.
   std::vector<MaskJoint> m_Joints;
   AssetId m_JointsSkeleton;
   // Whether m_JointsSkeleton's joints have been read since it was last set or invalidated.
   bool m_AreJointsLoaded = false;
};

}
