#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/RagdollFile.h"
#include "Pikzel/Scene/Entity.h"
#include "PikzelEd/Panels/Panel.h"
#include "PikzelEd/PhysicsDebugLines.h"
#include "PikzelEd/RagdollMeshes.h"
#include "PikzelImGui/FieldWidgets.h"
#include "PikzelImGui/JointPicker.h"

#include <rtm/types.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Pikzel {

class AnimationSystem;
class AssetDatabase;
class Skeleton;

// Edits a ragdoll file (.pkragdoll, see Asset/RagdollFile.h): which joints get bodies, each body's
// shape, each joint's limits, the relaxed pose, and the settings of the whole ragdoll. A ragdoll is
// started with New Ragdoll on a skeleton's menu in the asset browser, which fits one to the meshes
// skinned to it; double-clicking it opens it here.
//
// Editing
// -------
// As in the material editor (see MaterialEditorPanel), the ragdoll being edited is a copy, saved to
// its file and compiled only when applied, and Revert goes back to the saved one. A ragdoll that
// CheckRagdollDefinition rejects cannot be applied: the panel says why. One whose joints do not
// suit its skeleton (BindRagdoll) can, with a warning, since a ragdoll names joints rather than
// belonging to one skeleton, but it will not be built on that skeleton.
//
// The ragdoll is shown in the viewport rather than in a preview of its own: the editor draws the
// edited copy (see GetPreview and AddRagdollLines) on every character whose Ragdoll uses the asset,
// and on the selected character, whether or not it has a Ragdoll yet, posed as the scene has it.
// So it is fitted against the character as it really stands, and, while playing, can be watched
// falling with Simulated ticked (though the bodies are built from the compiled ragdoll, so changes
// show in the simulation only once applied).
//
// Fitting and relaxing
// --------------------
// Fit replaces the bones with a fit (see Asset/RagdollFitting.h) to the chosen meshes, which
// default to all those skinned to the ragdoll's skeleton: leaving out a prop or a cape keeps it
// from fattening the shape of the bone it rides with. Set Relaxed Pose sets every bone's relaxed
// rotation (see RagdollBone::relaxedRotation) from a frame of a clip, or from the selected
// character's pose, for the pose a limp ragdoll settles into.
class RagdollEditorPanel final : public Panel {
public:
   using CompileCallback = std::function<void(AssetId)>;

   // animation loads the skeletons and clips the panel reads, as the properties panel's does.
   RagdollEditorPanel(AssetDatabase& database, AnimationSystem& animation, CompileCallback onCompile);
   ~RagdollEditorPanel() override;

   // Edits the ragdoll file with this source id, and opens the panel.
   void Open(AssetId source);

   // What the viewport should draw in place of the compiled ragdoll: the edited copy, while the
   // panel is open with a ragdoll that could be read. None otherwise.
   std::optional<RagdollPreview> GetPreview() const;

   // Forgets the meshes offered for fitting, which a recompile may have changed.
   void InvalidateAssets(std::span<const AssetId> ids);

protected:
   void OnImGui(EditorContext& context) override;

private:
   // A RotationEditor keeps the address of the rotation it shows, so the rotations being edited
   // are kept here, at addresses that stay put, rather than made on the stack each frame. They
   // are held through a pointer because rtm::quatf is SIMD-aligned, which would pad the panel.
   struct EditedRotations {
      rtm::quatf relaxed;
      rtm::quatf box;
   };

   // Reads the ragdoll from its file into the saved and edited copies.
   void Load();
   void Apply();
   // Checks the edited ragdoll: why it cannot be applied, in m_Problem, and why it cannot be used
   // on its skeleton, in m_SkeletonProblem.
   void Check(const Skeleton* skeleton);

   void DrawHeader();
   void DrawSettings(const Skeleton* skeleton);
   void DrawFit();
   void DrawRelaxedPose(const EditorContext& context);
   void DrawBones(const Skeleton* skeleton);
   void DrawBone(const Skeleton* skeleton, uint32_t index);

   // Adds a bone for joint, below the nearest ancestor with a bone, taking over the bones below it
   // that hung from that ancestor; or as the new root, if joint is above the root.
   void AddBone(const Skeleton& skeleton, const std::string& joint);
   // Whether joint can be given a bone (see AddBone), and if not, why not.
   std::optional<std::string> FindAddBoneProblem(const Skeleton& skeleton, const std::string& joint) const;
   // Removes a bone, hanging its children from its parent. A root can be removed only if it
   // has one child, which becomes the root.
   void RemoveBone(uint32_t index);
   // Sets every bone's relaxed rotation from a pose of skeleton, in model space. Returns how many
   // bones the skeleton has no joints for, which are left as they were.
   uint32_t SetRelaxedPose(const Skeleton& skeleton, std::span<const rtm::vqvf> modelPose);
   // The meshes skinned to the edited ragdoll's skeleton, unless they are already listed.
   void LoadMeshes();

   AssetDatabase& m_Database;
   AnimationSystem& m_Animation;
   CompileCallback m_OnCompile;

   // The ragdoll file being edited, by its source id, which is also its asset's id, and its name.
   AssetId m_Source;
   std::string m_Name;
   // The ragdoll as being edited, and as saved.
   RagdollSource m_Edited;
   RagdollSource m_Saved;
   // Why the file could not be read, if it could not.
   std::string m_Error;
   std::string m_Problem;
   std::string m_SkeletonProblem;
   bool m_IsApplyRequested = false;
   std::optional<uint32_t> m_SelectedBone;
   // The character the ragdoll is previewed on: the selection, as of the last frame drawn.
   Entity m_PreviewCharacter;

   // The meshes that Fit fits to, which of them are ticked, and which skeleton they were found
   // for.
   std::vector<SkinnedMesh> m_Meshes;
   std::vector<bool> m_IsMeshChosen;
   std::optional<AssetId> m_MeshesSkeleton;

   // The skeleton's joints, for choosing one to add a bone for.
   std::vector<JointListEntry> m_Joints;
   AssetId m_JointsSkeleton;
   std::string m_JointSearch;
   std::string m_NewBoneJoint;

   // The clip, and time in it, that Set Relaxed Pose takes the pose from.
   AssetId m_Clip;
   float m_ClipTime = 0.0f;
   // What the last Fit or Set Relaxed Pose did, shown under the header.
   std::string m_Message;

   std::unique_ptr<EditedRotations> m_Rotations;
   RotationEditor m_RelaxedRotationEditor;
   RotationEditor m_BoxRotationEditor;
};

}
