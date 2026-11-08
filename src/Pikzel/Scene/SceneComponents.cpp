#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/Transform.h"

#include <array>
#include <numbers>

namespace Pikzel {

namespace {

constexpr std::array s_LightTypeValues = {
   EnumValue{"Directional", static_cast<int64_t>(LightType::Directional)},
   EnumValue{"Point", static_cast<int64_t>(LightType::Point)},
   EnumValue{"Spot", static_cast<int64_t>(LightType::Spot)},
};

}


void RegisterSceneComponents(ComponentRegistry& registry) {
   // Registered in the order scene files list them and the editor shows them.

   registry.Register<Name>("Name")
      .Field<&Name::Value>("value");

   registry.Register<Transform>("Transform")
      .Vector3Field<&Transform::Translation>("translation", {.unit = "m"})
      .QuaternionField<&Transform::Rotation>("rotation")
      .Vector3Field<&Transform::Scale>("scale");

   // Every field is saved, whatever the type of light: the cone angles are kept for a point
   // light, so that changing a light's type and back does not lose them.
   registry.Register<Light>("Light")
      .Field<&Light::Type>("type", {.enumValues = s_LightTypeValues})
      .Field<&Light::Color>("color", {.hint = FieldHint::Color})
      .Field<&Light::Intensity>("intensity", {.min = 0.0f, .max = 1e6f})
      .Field<&Light::Range>("range", {.min = 0.01f, .max = 1e4f, .speed = 0.05f, .unit = "m"})
      .Field<&Light::InnerConeAngle>("innerConeAngle", {.hint = FieldHint::Angle, .min = 0.0f, .max = std::numbers::pi_v<float> / 2.0f})
      .Field<&Light::OuterConeAngle>("outerConeAngle", {.hint = FieldHint::Angle, .min = 0.0f, .max = std::numbers::pi_v<float> / 2.0f});

   // Only the Source is described. The Mesh handle is runtime state, filled in by whoever
   // resolves the Source, and is neither saved nor edited.
   //
   // The source is not editable yet: changing it would also mean uploading the new model and
   // resolving the handle again, which belongs with the resource manager.
   registry.Register<MeshInstance>("MeshInstance")
      .Field<&MeshInstance::Source, &MeshSource::Model>("model", {.isEditable = false, .isRequired = true})
      .Field<&MeshInstance::Source, &MeshSource::Index>("meshIndex", {.isEditable = false});
}

}
