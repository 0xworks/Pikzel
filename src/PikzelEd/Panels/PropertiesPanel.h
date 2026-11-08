#pragma once

#include "PikzelEd/Panels/Panel.h"

#include <array>

namespace Pikzel {

struct Light;
struct Transform;

// Shows the selected entity's components and lets them be edited.
//
// Each component type has a hand-written section built from the editor's widgets. Once there
// are more component types, these sections can be generated from component metadata
// (reflection) instead.
//
// Edits are written straight into the scene for now. When the editor has undo, they will go
// through commands instead, using the EditResult the widgets return.
class PropertiesPanel final : public Panel {
public:
   PropertiesPanel();

protected:
   void OnImGui(EditorContext& context) override;

private:
   void DrawTransform(Entity entity, Transform& transform);
   void DrawLight(Light& light);

   // The rotation as Euler angles, as last shown or edited, and the quaternion (x, y, z, w)
   // they were shown for. See DrawTransform. The quaternion is kept as plain floats: it is
   // only compared, and rtm::quatf's SIMD alignment would pad the panel for nothing.
   Entity m_EulerEntity;
   std::array<float, 4> m_EulerRotation = {0.0f, 0.0f, 0.0f, 1.0f};
   std::array<float, 3> m_EulerDegrees = {};
};

}
