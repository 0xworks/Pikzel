#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Scene/Entity.h"
#include "Pikzel/Renderer/DebugLine.h"
#include "PikzelAssetPipeline/RagdollFile.h"
#include "PikzelEd/Panels/AssetFileEditorPanel.h"
#include "PikzelEd/RagdollMeshes.h"
#include "PikzelEd/ScenePreview.h"
#include "PikzelEd/HistoryControls.h"
#include "PikzelEd/SnapshotHistory.h"
#include "PikzelEd/TransformGizmo.h"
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
class AssetManager;
class CommandList;
class GraphicsDevice;
class ImGuiRenderer;
class Skeleton;
class Toasts;

// Edits a ragdoll file (.pkragdoll, see PikzelAssetPipeline/RagdollFile.h): which joints get bodies, each body's
// shape, each joint's limits, the relaxed pose, and the settings of the whole ragdoll. A ragdoll is
// started with New Ragdoll on a skeleton's menu in the asset browser, which fits one to the meshes
// skinned to it; double-clicking it opens it here.
//
// Editing
// -------
// As in the material editor (see MaterialEditorPanel), the ragdoll being edited is a copy, saved to
// its file and compiled only when applied, and Revert goes back to the saved one. The copy has an
// undo history of its own (see SnapshotHistory and RecordEdit), which Ctrl+Z and Ctrl+Y step
// through while the panel has the focus. Opening another ragdoll with changes not applied asks what
// to do with them (see AssetEditorPanel). A ragdoll that
// CheckRagdollDefinition rejects cannot be applied: the panel says why. One whose joints do not
// suit its skeleton (BindRagdoll) can, with a warning, since a ragdoll names joints rather than
// belonging to one skeleton, but it will not be built on that skeleton.
//
// See AssetFileEditorPanel for what happens if the ragdoll's file is changed outside the editor
// while it is open here.
//
// The preview
// -----------
// The ragdoll being edited is shown in a preview of the panel's own (see ScenePreview): the model
// its skeleton came from, in its rest pose, with the edited bones' shapes and joint limits drawn
// over it, the selected bone highlighted. Each bone has a dot at its shape's middle, and clicking
// one selects the bone, as the bone list does. The scene viewport draws only the compiled ragdoll
// (with its physics view), so what is shown there is what a game would build; edits are seen here
// until they are applied.
//
// The preview can show the relaxed pose instead of the rest pose (m_IsRelaxedPoseShown), following
// edits to it as they are made. A shape is in its joint's frame, so it can be edited in either.
//
// The selected bone's shape has the viewport's transform gizmo on it (see
// TransformGizmo::DrawRagdollShape), with the same operations and shortcuts (W, E, R), to move,
// turn and resize it on the model.
//
// Fitting and relaxing
// --------------------
// Fit replaces the bones that a fit makes (see Asset/RagdollFitting.h), and keeps the others, such as
// hands and feet a designer added, as well as each bone's Self Colliding and Muscle Strength. It fits to the chosen meshes, which
// default to all those skinned to the ragdoll's skeleton: leaving out a prop or a cape keeps it
// from fattening the shape of the bone it rides with. Set Relaxed Pose sets every bone's relaxed
// rotation (see RagdollBone::relaxedRotation) from a frame of a clip, or from the selected
// character's pose in the scene, for the pose a limp ragdoll settles into.
class RagdollEditorPanel final : public AssetFileEditorPanel {
public:
   // animation loads the skeletons and clips the panel reads, as the properties panel's does. The
   // preview is drawn with device, imGuiRenderer and assets; framesInFlight is the swap chain's.
   RagdollEditorPanel(GraphicsDevice& device, const ImGuiRenderer& imGuiRenderer, AssetManager& assets, AssetDatabase& database, AnimationSystem& animation, uint32_t framesInFlight, Toasts& toasts, CompileCallback onCompile);
   ~RagdollEditorPanel() override;

   // Edits the ragdoll file with this source id, and opens the panel. If another has edits not
   // applied, the panel asks about them first.
   void Open(AssetId source);

   // Records rendering the preview, if the panel showed it this frame.
   void Render(CommandList& commandList, uint32_t inFlightIndex) override;

   // Forgets the meshes offered for fitting, and the preview's copies of assets, which a recompile
   // may have changed. Call AssetManager::Invalidate first.
   void InvalidateAssets(std::span<const AssetId> ids) override;

protected:
   void OnImGui(EditorContext& context) override;
   void Load() override;
   bool HasEdits() const override;
   std::function<void()> PrepareReload(const std::string& text) override;
   std::string WriteEdits() const override;
   void MarkApplied() override;

private:
   // A RotationEditor keeps the address of the rotation it shows, so the rotations being edited
   // are kept here, at addresses that stay put, rather than made on the stack each frame. They
   // are held through a pointer because rtm::quatf is SIMD-aligned, which would pad the panel.
   struct EditedRotations {
      rtm::quatf relaxed;
      rtm::quatf box;
   };

   // Checks the edited ragdoll: why it cannot be applied, in m_Problem, and why it cannot be used
   // on its skeleton, in m_SkeletonProblem.
   void Check(const Skeleton* skeleton);

   void DrawHeader();
   // Records the edited copy as an undo step, if it changed and no edit is under way.
   void RecordEdit();
   void Undo();
   void Redo();
   void OnHistoryAction(HistoryAction action);
   void ForgetMissingSelection();
   void DrawProperties(const EditorContext& context, const Skeleton* skeleton);
   // Builds the preview's scene for the edited ragdoll's skeleton, if it is not built for it already.
   void UpdatePreviewScene();
   // Poses the preview's skeleton in its rest pose, or the edited ragdoll's relaxed pose if that is
   // to be shown. Returns the entity whose SkeletonPose it is, or null if there is none.
   Entity PosePreview(const Skeleton& skeleton);
   // Draws the preview, size in display units, and the edited ragdoll over it.
   void DrawPreview(const Skeleton* skeleton, ImVec2 size);
   void DrawGizmoButtons();
   void HandleGizmoShortcuts();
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

   AnimationSystem& m_Animation;

   // The ragdoll as being edited, and as saved.
   RagdollSource m_Edited;
   RagdollSource m_Saved;
   std::string m_Problem;
   std::string m_SkeletonProblem;
   bool m_IsApplyRequested = false;
   // The edited copy's undo history, and the name of the step the next RecordEdit records, if a
   // button gave it one this frame.
   SnapshotHistory<RagdollSource> m_History;
   std::string m_EditDescription;
   std::optional<uint32_t> m_SelectedBone;
   // The entity selected in the scene, as of the last frame drawn, for Set Relaxed Pose.
   Entity m_SelectedCharacter;

   // The preview: the skeleton its scene was built for, why it could not be, if it could not, and
   // whether a recompile asks for it to be built again. The lines drawn over it are worked out
   // while the panel is drawn, and kept for Render.
   ScenePreview m_Preview;
   AssetId m_PreviewSkeleton;
   std::string m_PreviewError;
   bool m_IsPreviewRebuildRequested = false;
   // Whether the preview is in the relaxed pose rather than the rest pose.
   bool m_IsRelaxedPoseShown = false;
   std::vector<DebugLine> m_PreviewLines;
   // Moves, turns and resizes the selected bone's shape in the preview.
   TransformGizmo m_Gizmo;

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
