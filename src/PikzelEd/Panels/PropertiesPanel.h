#pragma once

#include "PikzelEd/Panels/Panel.h"
#include "PikzelEd/UndoHistory.h"
#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "PikzelImGui/FieldWidgets.h"
#include "PikzelImGui/JointPicker.h"
#include "PikzelImGui/Widgets.h"

#include <rtm/quatf.h>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace Pikzel {

class AnimationSystem;
class AssetDatabase;
class Scene;
struct ComponentDescription;
struct Animator;
struct CharacterController;
struct Collider;
struct SkyLight;
struct Light;
struct MeshInstance;
struct Script;
struct ScriptFieldDescription;
struct ScriptFieldValue;
struct Socket;
struct Transform;

// Shows the selected entity's components and lets them be edited, added and removed.
//
// The panel lists components from the ComponentRegistry rather than naming their types, so
// it shows any registered component, including ones the editor has never heard of. Each
// component is drawn from its field descriptions (see DrawFields): one widget per field,
// chosen by its FieldType and hints (see PikzelImGui/FieldWidgets.h).
//
// That is the default, not a rule. Some components need editing that their fields alone
// cannot describe, and get a hand-written section instead (see DrawComponent): Light shows
// only the fields that apply to its type of light, for example, and SkyLight picks its
// panorama from the project's environment assets. Generated sections cover the
// common case, so hand-written ones are kept for components where they add something.
//
// Edits are written straight into the scene by the widgets, and recorded for undo as they
// finish (see EntityEditRecorder in UndoHistory.h).
//
// The Animator's section also lists the inputs of the graph it plays, read from the graph's
// instance, which the animation system owns, with the values the Animator gives them, which
// are saved and undone like the rest of the Animator.
//
// A Script's section has Edit Script, which reports the script's class to onEditScript, for the
// editor to open its source in the code editor, and a row for each field the class exposes (see
// DrawScript, and "Script fields" in docs/Scripting.md).
class PropertiesPanel final : public Panel {
public:
   using EditScriptCallback = std::function<void(const std::string& className)>;

   // animation is the system playing the scene's Animators, for the inputs of their graphs.
   PropertiesPanel(AnimationSystem& animation, EditScriptCallback onEditScript);

protected:
   void OnImGui(EditorContext& context) override;

private:
   EditResult DrawComponent(const ComponentDescription& description, void* component, const EditorContext& context);
   // Draws each field with its widget (see PikzelImGui/FieldWidgets.h), except entity fields, which
   // need the scene to name and choose entities.
   EditResult DrawFields(const ComponentDescription& description, void* component, const EditorContext& context);
   // One field, as DrawField does, except that a field naming a joint is chosen from the joints
   // of the skeleton the selected entity animates, once it has loaded.
   EditResult DrawFieldOrJoint(const FieldDescription& field, void* object, const EditorContext& context);
   // A List field's elements, each with a button removing it, and a button adding one.
   EditResult DrawListField(const FieldDescription& field, void* component, const EditorContext& context);
   EditResult DrawTransform(Transform& transform);
   EditResult DrawLight(Light& light);
   EditResult DrawSkyLight(SkyLight& environment, const EditorContext& context);
   EditResult DrawMeshInstance(MeshInstance& instance, const EditorContext& context);
   EditResult DrawAnimator(Animator& animator, const EditorContext& context);
   EditResult DrawGraphInputs(Animator& animator, const EditorContext& context);
   EditResult DrawSocket(Socket& socket, const EditorContext& context);
   EditResult DrawCharacterController(const ComponentDescription& description, CharacterController& controller, const EditorContext& context);
   bool FitCharacter(const EditorContext& context, CharacterController& controller);
   EditResult DrawCollider(const ComponentDescription& description, Collider& collider, const EditorContext& context);
   EditResult DrawScriptClassRow(const char* label, std::string& className, const EditorContext& context);
   EditResult DrawScript(Script& script, const EditorContext& context);
   EditResult DrawScriptFieldValue(const ScriptFieldDescription& field, ScriptFieldValue& value, const EditorContext& context);
   static void DrawPrimaryCameraWarning(const Scene& scene);
   // Returns the component added, if one was.
   const ComponentDescription* DrawAddComponent(const EditorContext& context);

   AnimationSystem& m_Animation;
   EditScriptCallback m_OnEditScript;
   // Edits Transform's rotation, and Quaternion fields, as Euler angles.
   RotationEditor m_RotationEditor;
   // The rotations of Quaternion script fields being shown, by field name. RotationEditor knows a
   // rotation by its address, so each is copied into a place of its own that stays put from frame
   // to frame, rather than into a local.
   std::map<std::string, rtm::quatf, std::less<>> m_ScriptRotations;

   EntityEditRecorder m_EditRecorder;

   // The joints of the skeleton a Socket is chosen from, kept while the same skeleton is shown,
   // and what is typed into the joint list's search box.
   AssetId m_SocketJointsSkeleton;
   std::vector<JointListEntry> m_SocketJoints;
   std::string m_JointSearch;
   // Likewise, the joints of the skeleton the selected entity animates, for its components'
   // fields naming joints (FieldHint::Joint), such as a FootPlacement's legs.
   AssetId m_FieldJointsSkeleton;
   std::vector<JointListEntry> m_FieldJoints;

   // How far above its entity's origin a character model's feet were when its capsule was last
   // fitted (see FitCharacter), for the warning that it will float or sink.
   struct FootOffset {
      Entity entity;
      float offset = 0.0f;
   };
   std::optional<FootOffset> m_FootOffset;

   // The mesh of the Mesh Instance being shown, for the names of its submeshes' own materials. Kept
   // so that it is not loaded again every frame.
   AssetHandle<MeshAsset> m_Mesh;
};

}
