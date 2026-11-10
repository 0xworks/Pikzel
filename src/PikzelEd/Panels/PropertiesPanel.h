#pragma once

#include "PikzelEd/Panels/Panel.h"
#include "PikzelEd/UndoHistory.h"
#include "PikzelImGui/FieldWidgets.h"
#include "PikzelImGui/Widgets.h"

namespace Pikzel {

class AssetDatabase;
class Scene;
struct ComponentDescription;
struct Animator;
struct Environment;
struct Light;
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
// only the fields that apply to its type of light, for example, and Environment picks its
// panorama from the project's environment assets. Generated sections cover the
// common case, so hand-written ones are kept for components where they add something.
//
// Edits are written straight into the scene by the widgets, and recorded for undo as they
// finish (see EntityEditRecorder in UndoHistory.h).
class PropertiesPanel final : public Panel {
public:
   PropertiesPanel();

protected:
   void OnImGui(EditorContext& context) override;

private:
   EditResult DrawComponent(const ComponentDescription& description, void* component, const EditorContext& context);
   // assets names the assets that fields refer to.
   EditResult DrawFields(const ComponentDescription& description, void* component, const AssetDatabase& assets);
   EditResult DrawTransform(Transform& transform);
   EditResult DrawLight(Light& light);
   EditResult DrawEnvironment(Environment& environment, const EditorContext& context);
   EditResult DrawAnimator(Animator& animator, const EditorContext& context);
   EditResult DrawSkeletonEntity(Animator& animator, const EditorContext& context);
   // Returns the component added, if one was.
   const ComponentDescription* DrawAddComponent(const EditorContext& context);

   // Edits Transform's rotation, and Quaternion fields, as Euler angles.
   RotationEditor m_RotationEditor;

   EntityEditRecorder m_EditRecorder;
};

}
