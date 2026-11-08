#include "PikzelEd/Panels/PropertiesPanel.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/UI/Scoped.h"
#include "PikzelEd/UI/Theme.h"
#include "PikzelEd/UI/Widgets.h"

#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <numbers>
#include <optional>
#include <string>

namespace Pikzel {

namespace {

constexpr float s_DegreesPerRadian = 180.0f / std::numbers::pi_v<float>;


// Euler angles
// ------------
// A rotation is stored as a quaternion, but edited as three angles, about the X, Y and Z axes,
// which people can reason about. The editor's convention: rotate about X first, then Y, then
// Z, each about the fixed world axes. As quaternions that is q = qz * qy * qx (the rightmost
// applies first). RTM's quat_mul(a, b) means "a, then b", so it is written
// quat_mul(quat_mul(qx, qy), qz).
//
// Going back from a quaternion to angles is the standard roll-pitch-yaw extraction for that
// order. It is ambiguous at the poles (Y at +-90 degrees, "gimbal lock"), where X and Z rotate
// about the same axis and only their sum is determined, and in general several sets of
// angles give the same rotation. See DrawTransform for why that matters.
rtm::quatf FromEulerDegrees(const std::array<float, 3>& degrees) {
   const rtm::quatf x = rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), degrees[0] / s_DegreesPerRadian);
   const rtm::quatf y = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), degrees[1] / s_DegreesPerRadian);
   const rtm::quatf z = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 0.0f, 1.0f), degrees[2] / s_DegreesPerRadian);
   return rtm::quat_normalize(rtm::quat_mul(rtm::quat_mul(x, y), z));
}


std::array<float, 3> ToEulerDegrees(const rtm::quatf& rotation) {
   const float x = rtm::quat_get_x(rotation);
   const float y = rtm::quat_get_y(rotation);
   const float z = rtm::quat_get_z(rotation);
   const float w = rtm::quat_get_w(rotation);
   const float angleX = std::atan2(2.0f * (w * x + y * z), 1.0f - 2.0f * (x * x + y * y));
   // Rounding can push the sine just past +-1 near the poles.
   const float angleY = std::asin(std::clamp(2.0f * (w * y - z * x), -1.0f, 1.0f));
   const float angleZ = std::atan2(2.0f * (w * z + x * y), 1.0f - 2.0f * (y * y + z * z));
   return {angleX * s_DegreesPerRadian, angleY * s_DegreesPerRadian, angleZ * s_DegreesPerRadian};
}


// rtm::quatf and rtm::vector4f can be the same SIMD type, so this cannot overload ToArray.
std::array<float, 4> QuatToArray(const rtm::quatf& rotation) {
   std::array<float, 4> result = {};
   rtm::quat_store(rotation, result.data());
   return result;
}


std::array<float, 3> ToArray(const rtm::vector4f& vector) {
   std::array<float, 3> result = {};
   rtm::vector_store3(vector, result.data());
   return result;
}


rtm::vector4f ToVector(const std::array<float, 3>& value) {
   return rtm::vector_load3(value.data());
}

}


PropertiesPanel::PropertiesPanel()
: Panel("Properties") {}


void PropertiesPanel::OnImGui(EditorContext& context) {
   Scene& scene = context.scene;
   const Entity entity = context.selection;
   if (entity.IsNull() || !scene.IsValid(entity)) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextUnformatted("Nothing selected");
      return;
   }

   // Identity first: who this entity is. The name is the panel's heading. Name is an optional
   // component, so an entity without one gets one when the user first types a name.
   if (Name* name = scene.TryGet<Name>(entity)) {
      Widgets::EditableHeading("Name", name->Value, UnnamedEntityLabel);
   } else if (std::string newName; Widgets::EditableHeading("Name", newName, UnnamedEntityLabel)) {
      scene.Add<Name>(entity, Name{std::move(newName)});
   }
   ImGui::Spacing();

   if (Widgets::Section("Transform")) {
      DrawTransform(entity, scene.Get<Transform>(entity));
   }

   if (Light* light = scene.TryGet<Light>(entity); light != nullptr && Widgets::Section("Light")) {
      DrawLight(*light);
   }

   if (const MeshInstance* mesh = scene.TryGet<MeshInstance>(entity); mesh != nullptr && Widgets::Section("Mesh Instance")) {
      if (const PropertyTable table("MeshInstance"); table) {
         Widgets::Text("Mesh", mesh->Mesh.IsNull() ? std::string("None") : std::format("{}", mesh->Mesh.Index));
      }
   }
}


void PropertiesPanel::DrawTransform(const Entity entity, Transform& transform) {
   const PropertyTable table("Transform");
   if (!table) {
      return;
   }

   std::array<float, 3> translation = ToArray(transform.Translation);
   if (Widgets::Vec3("Translation", translation)) {
      transform.Translation = ToVector(translation);
   }

   // The angles shown are kept between frames rather than worked out from the quaternion
   // every frame. Because several sets of angles describe the same rotation, converting the
   // edited angles to a quaternion and back can give a different set: drag Y past 90 degrees
   // and X and Z would jump by 180. So the angles are only worked out afresh when the
   // rotation was changed by something other than this panel (or another entity is shown).
   if (entity != m_EulerEntity || QuatToArray(transform.Rotation) != m_EulerRotation) {
      m_EulerEntity = entity;
      m_EulerRotation = QuatToArray(transform.Rotation);
      m_EulerDegrees = ToEulerDegrees(transform.Rotation);
   }
   if (Widgets::Vec3("Rotation", m_EulerDegrees, 0.0f, {.speed = 0.5f, .format = "%.1f\xC2\xB0"})) {
      transform.Rotation = FromEulerDegrees(m_EulerDegrees);
      m_EulerRotation = QuatToArray(transform.Rotation);
   }

   std::array<float, 3> scale = ToArray(transform.Scale);
   if (Widgets::Vec3("Scale", scale, 1.0f)) {
      transform.Scale = ToVector(scale);
   }
}


void PropertiesPanel::DrawLight(Light& light) {
   const PropertyTable table("Light");
   if (!table) {
      return;
   }

   // In LightType's order.
   static constexpr const char* typeNames[] = {"Directional", "Point", "Spot"};
   int type = static_cast<int>(light.Type);
   if (Widgets::Combo("Type", type, typeNames)) {
      light.Type = static_cast<LightType>(type);
   }

   Widgets::LinearColor("Color", light.Color);

   // Intensities span many orders of magnitude (a candle is about 1 cd, the sun 100,000 lux),
   // so the drag speed follows the value.
   const bool isDirectional = light.Type == LightType::Directional;
   Widgets::Float("Intensity", light.Intensity, {.speed = std::max(light.Intensity * 0.005f, 0.01f), .min = 0.0f, .max = 1e6f, .format = isDirectional ? "%.1f lux" : "%.2f cd"});

   if (!isDirectional) {
      bool hasRange = light.Range.has_value();
      if (Widgets::Checkbox("Limited Range", hasRange)) {
         light.Range = hasRange ? std::optional(10.0f) : std::nullopt;
      }
      if (light.Range) {
         Widgets::Float("Range", *light.Range, {.speed = 0.05f, .min = 0.01f, .max = 1e4f, .format = "%.2f m"});
      }
   }

   if (light.Type == LightType::Spot) {
      Widgets::Angle("Inner Cone", light.InnerConeAngle, 0.0f, 90.0f);
      Widgets::Angle("Outer Cone", light.OuterConeAngle, 0.0f, 90.0f);
      // The light fades from the inner angle to the outer one, so the inner cannot be wider.
      light.InnerConeAngle = std::min(light.InnerConeAngle, light.OuterConeAngle);
   }
}

}
