#pragma once

#include "PikzelEd/Panels/Panel.h"
#include "PikzelEd/UI/Widgets.h"
#include "PikzelEd/UndoHistory.h"

#include <rtm/quatf.h>

#include <array>

namespace Pikzel {

class AssetDatabase;
class Scene;
struct ComponentDescription;
struct Environment;
struct FieldDescription;
struct Light;
struct Transform;

// Shows the selected entity's components and lets them be edited, added and removed.
//
// The panel lists components from the ComponentRegistry rather than naming their types, so
// it shows any registered component, including ones the editor has never heard of. Each
// component is drawn from its field descriptions (see DrawFields): one widget per field,
// chosen by its FieldType and hints.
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
   EditResult DrawField(const FieldDescription& field, void* component, const AssetDatabase& assets);
   EditResult DrawTransform(Transform& transform);
   EditResult DrawLight(Light& light);
   EditResult DrawEnvironment(Environment& environment, const EditorContext& context);
   // Returns the component added, if one was.
   const ComponentDescription* DrawAddComponent(const EditorContext& context);

   // Edits a rotation as Euler angles. See the definition for why the angles are kept.
   EditResult EditRotation(const char* label, rtm::quatf& rotation);

   // The rotation as Euler angles, as last shown or edited, which quaternion that was (by
   // address) and its value (x, y, z, w) when shown. The value is kept as plain floats: it is
   // only compared, and rtm::quatf's SIMD alignment would pad the panel for nothing.
   const rtm::quatf* m_EulerSource = nullptr;
   std::array<float, 4> m_EulerRotation = {0.0f, 0.0f, 0.0f, 1.0f};
   std::array<float, 3> m_EulerDegrees = {};

   EntityEditRecorder m_EditRecorder;
};

}
