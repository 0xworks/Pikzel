#include "PikzelEd/Panels/PropertiesPanel.h"
#include "Pikzel/Asset/AssetDatabase.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Environment.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/Panels/AssetBrowserPanel.h"
#include "PikzelEd/UI/Scoped.h"
#include "PikzelEd/UI/Theme.h"
#include "PikzelEd/UI/Widgets.h"

#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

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


// The ImGui format string for a float field: three decimals, then the unit if it has one.
// ImGui formats are printf formats, so a % in the unit is doubled to print as itself.
std::string MakeFloatFormat(const std::string_view unit) {
   std::string format = "%.3f";
   if (!unit.empty()) {
      format += ' ';
      for (const char c : unit) {
         if (c == '%') {
            format += '%';
         }
         format += c;
      }
   }
   return format;
}


std::string ToUtf8(const std::filesystem::path& path) {
   const std::u8string text = path.generic_u8string();
   return {text.begin(), text.end()};
}

}


PropertiesPanel::PropertiesPanel()
: Panel("Properties") {}


void PropertiesPanel::OnImGui(EditorContext& context) {
   Scene& scene = context.scene;
   const Entity entity = context.selection;
   if (entity.IsNull() || !scene.IsValid(entity)) {
      // Finishes recording an edit to an entity that was just deselected.
      m_EditRecorder.End(context, false, false, {});
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextUnformatted("Nothing selected");
      return;
   }

   // Every edit below is made in place, and recorded for undo by m_EditRecorder, under the
   // description of whatever changed first.
   m_EditRecorder.Begin(scene, context.components, entity);
   bool isChanged = false;
   std::string editDescription = std::format("Edit {}", GetEntityLabel(scene, entity));

   // Identity first: who this entity is. The name is the panel's heading, rather than a
   // section of its own. Name is an optional component, so an entity without one gets one
   // when the user first types a name.
   if (Name* name = scene.TryGet<Name>(entity)) {
      isChanged |= static_cast<bool>(Widgets::EditableHeading("Name", name->Value, UnnamedEntityLabel));
   } else if (std::string newName; Widgets::EditableHeading("Name", newName, UnnamedEntityLabel)) {
      scene.Add<Name>(entity, Name{std::move(newName)});
      isChanged = true;
   }
   if (isChanged) {
      editDescription = "Rename Entity";
   }
   ImGui::Spacing();

   // A component removed from its section's menu is removed after the loop, so that nothing
   // is drawn from a component that no longer exists.
   const ComponentDescription* toRemove = nullptr;
   for (const ComponentDescription& description : context.components.GetComponents()) {
      if (description.type == typeid(Name)) {
         continue;
      }
      void* component = description.tryGet(scene, entity);
      if (component == nullptr) {
         continue;
      }

      const ScopedId id(&description);
      const bool isOpen = Widgets::Section(description.label.c_str());
      // Right-clicking the section's header opens its menu. Core components, which every
      // entity has, cannot be removed.
      if (!description.isCore && ImGui::BeginPopupContextItem("ComponentMenu")) {
         if (ImGui::MenuItem("Remove Component")) {
            toRemove = &description;
         }
         ImGui::EndPopup();
      }
      if (isOpen) {
         isChanged |= static_cast<bool>(DrawComponent(description, component, context));
      }
   }
   if (toRemove != nullptr) {
      toRemove->remove(scene, entity);
      editDescription = std::format("Remove {}", toRemove->label);
      isChanged = true;
   }

   ImGui::Spacing();
   if (const ComponentDescription* added = DrawAddComponent(context)) {
      editDescription = std::format("Add {}", added->label);
      isChanged = true;
   }

   // A widget held down (a drag, a text field being typed in) is an edit still under way.
   m_EditRecorder.End(context, isChanged, ImGui::IsAnyItemActive(), editDescription);
}


// Chooses how to draw a component: a hand-written section for components that need one, and
// one generated from its fields for everything else.
EditResult PropertiesPanel::DrawComponent(const ComponentDescription& description, void* component, const EditorContext& context) {
   if (description.type == typeid(Transform)) {
      return DrawTransform(*static_cast<Transform*>(component));
   }
   if (description.type == typeid(Light)) {
      return DrawLight(*static_cast<Light*>(component));
   }
   if (description.type == typeid(Environment)) {
      return DrawEnvironment(*static_cast<Environment*>(component), context);
   }

   return DrawFields(description, component, context.assetDatabase);
}


EditResult PropertiesPanel::DrawFields(const ComponentDescription& description, void* component, const AssetDatabase& assets) {
   EditResult result;
   const PropertyTable table(description.label.c_str());
   if (!table) {
      return result;
   }
   for (const FieldDescription& field : description.fields) {
      result |= DrawField(field, component, assets);
   }
   return result;
}


// One property row for a field, with the widget chosen by its type and hint. Fields that are
// not editable are drawn disabled, or as plain text where there is no widget to disable.
EditResult PropertiesPanel::DrawField(const FieldDescription& field, void* component, const AssetDatabase& assets) {
   const FieldSettings& settings = field.settings;
   const char* label = field.label.c_str();
   const Widgets::FloatSettings floatSettings = {
      .speed = settings.speed > 0.0f ? settings.speed : Widgets::FloatSettings{}.speed,
      .min = settings.min,
      .max = settings.max,
   };
   const std::string format = MakeFloatFormat(settings.unit);

   ImGui::BeginDisabled(!settings.isEditable);
   EditResult result;
   switch (field.type) {
      case FieldType::Bool:
         result = Widgets::Checkbox(label, field.Get<bool>(component));
         break;

      case FieldType::Float: {
         float& value = field.Get<float>(component);
         if (settings.hint == FieldHint::Angle) {
            result = Widgets::Angle(label, value, settings.min * s_DegreesPerRadian, settings.max * s_DegreesPerRadian);
         } else {
            Widgets::FloatSettings withFormat = floatSettings;
            withFormat.format = format.c_str();
            result = Widgets::Float(label, value, withFormat);
         }
         break;
      }

      case FieldType::Uint32:
         result = Widgets::Uint32(label, field.Get<uint32_t>(component));
         break;

      case FieldType::String:
         if (settings.isEditable) {
            result = Widgets::InputText(label, field.Get<std::string>(component));
         } else {
            Widgets::Text(label, field.Get<std::string>(component));
         }
         break;

      case FieldType::Path: {
         std::filesystem::path& path = field.Get<std::filesystem::path>(component);
         std::string text = ToUtf8(path);
         if (!settings.isEditable) {
            Widgets::Text(label, text);
         } else if ((result = Widgets::InputText(label, text))) {
            path = std::filesystem::path(std::u8string(text.begin(), text.end()));
         }
         break;
      }

      // An asset reference shows the asset's name, with its id in a tooltip. One the project
      // has no compiled asset for (its source was deleted, or failed to compile) is shown as
      // missing. Choosing a different asset is not supported yet.
      case FieldType::AssetId: {
         const AssetId id = field.Get<AssetId>(component);
         if (id.IsNull()) {
            Widgets::Text(label, "None");
         } else if (const AssetInfo* asset = assets.FindAsset(id)) {
            Widgets::Text(label, asset->name);
            ImGui::SetItemTooltip("%s %s", GetAssetTypeName(asset->type).data(), std::format("{}", id).c_str());
         } else {
            const ScopedColor color(ImGuiCol_Text, Theme::Warning);
            Widgets::Text(label, std::format("Missing {}", id));
         }
         break;
      }

      case FieldType::Float3: {
         std::array<float, 3>& value = field.Get<std::array<float, 3>>(component);
         if (settings.hint == FieldHint::Color) {
            result = Widgets::LinearColor(label, value);
         } else {
            result = Widgets::Vec3(label, value, 0.0f, floatSettings);
         }
         break;
      }

      case FieldType::OptionalFloat: {
         Widgets::FloatSettings withFormat = floatSettings;
         withFormat.format = format.c_str();
         // When first set, the value starts at 1, or as near to it as the limits allow.
         const float valueWhenSet = settings.min < settings.max ? std::clamp(1.0f, settings.min, settings.max) : 1.0f;
         result = Widgets::OptionalFloat(label, field.Get<std::optional<float>>(component), valueWhenSet, withFormat);
         break;
      }

      case FieldType::Vector3: {
         rtm::vector4f& vector = field.Get<rtm::vector4f>(component);
         std::array<float, 3> value = ToArray(vector);
         if ((result = Widgets::Vec3(label, value, 0.0f, floatSettings))) {
            vector = ToVector(value);
         }
         break;
      }

      case FieldType::Quaternion:
         result = EditRotation(label, field.Get<rtm::quatf>(component));
         break;

      case FieldType::Enum: {
         // The combo box lists the enum's values by name, in the order they were described.
         std::vector<const char*> names;
         std::vector<std::string> nameStorage;
         nameStorage.reserve(settings.enumValues.size());
         int index = -1;
         const int64_t current = field.GetEnum(component);
         for (const EnumValue& enumValue : settings.enumValues) {
            if (enumValue.value == current) {
               index = static_cast<int>(nameStorage.size());
            }
            nameStorage.emplace_back(enumValue.name);
         }
         for (const std::string& name : nameStorage) {
            names.push_back(name.c_str());
         }
         if ((result = Widgets::Combo(label, index, names)) && index >= 0) {
            field.SetEnum(component, settings.enumValues[static_cast<std::size_t>(index)].value);
         }
         break;
      }
   }
   ImGui::EndDisabled();
   return result;
}


EditResult PropertiesPanel::DrawTransform(Transform& transform) {
   EditResult result;
   const PropertyTable table("Transform");
   if (!table) {
      return result;
   }

   std::array<float, 3> translation = ToArray(transform.Translation);
   if (const EditResult edit = Widgets::Vec3("Translation", translation); edit) {
      transform.Translation = ToVector(translation);
      result |= edit;
   }

   result |= EditRotation("Rotation", transform.Rotation);

   // Unlike the generated rows, scale resets to 1 rather than 0, which is what makes
   // Transform worth a hand-written section.
   std::array<float, 3> scale = ToArray(transform.Scale);
   if (const EditResult edit = Widgets::Vec3("Scale", scale, 1.0f); edit) {
      transform.Scale = ToVector(scale);
      result |= edit;
   }
   return result;
}


// The angles shown are kept between frames rather than worked out from the quaternion every
// frame. Because several sets of angles describe the same rotation, converting the edited
// angles to a quaternion and back can give a different set: drag Y past 90 degrees and X and
// Z would jump by 180. So the angles are only worked out afresh when the rotation was changed
// by something other than this panel, or a different rotation is shown.
EditResult PropertiesPanel::EditRotation(const char* label, rtm::quatf& rotation) {
   if (&rotation != m_EulerSource || QuatToArray(rotation) != m_EulerRotation) {
      m_EulerSource = &rotation;
      m_EulerRotation = QuatToArray(rotation);
      m_EulerDegrees = ToEulerDegrees(rotation);
   }
   const EditResult result = Widgets::Vec3(label, m_EulerDegrees, 0.0f, {.speed = 0.5f, .format = "%.1f\xC2\xB0"});
   if (result) {
      rotation = FromEulerDegrees(m_EulerDegrees);
      m_EulerRotation = QuatToArray(rotation);
   }
   return result;
}


EditResult PropertiesPanel::DrawLight(Light& light) {
   EditResult result;
   const PropertyTable table("Light");
   if (!table) {
      return result;
   }

   // In LightType's order.
   static constexpr const char* typeNames[] = {"Directional", "Point", "Spot"};
   int type = static_cast<int>(light.Type);
   if (const EditResult edit = Widgets::Combo("Type", type, typeNames); edit) {
      light.Type = static_cast<LightType>(type);
      result |= edit;
   }

   result |= Widgets::LinearColor("Color", light.Color);

   // Intensities span many orders of magnitude (a candle is about 1 cd, the sun 100,000 lux),
   // so the drag speed follows the value, and the unit follows the type of light.
   const bool isDirectional = light.Type == LightType::Directional;
   result |= Widgets::Float("Intensity", light.Intensity, {.speed = std::max(light.Intensity * 0.005f, 0.01f), .min = 0.0f, .max = 1e6f, .format = isDirectional ? "%.1f lux" : "%.2f cd"});

   // Range and cone angles are shown only for the lights they apply to.
   if (!isDirectional) {
      result |= Widgets::OptionalFloat("Range", light.Range, 10.0f, {.speed = 0.05f, .min = 0.01f, .max = 1e4f, .format = "%.2f m"});
   }

   if (light.Type == LightType::Spot) {
      result |= Widgets::Angle("Inner Cone", light.InnerConeAngle, 0.0f, 90.0f);
      result |= Widgets::Angle("Outer Cone", light.OuterConeAngle, 0.0f, 90.0f);
      // The light fades from the inner angle to the outer one, so the inner cannot be wider.
      light.InnerConeAngle = std::min(light.InnerConeAngle, light.OuterConeAngle);
   }
   return result;
}


// The panorama is chosen from a list of the project's environment assets, or dropped on the
// list from the asset browser. The sky colors only matter without one, so they are only shown
// then. A scene uses one environment, so a second is pointed out.
EditResult PropertiesPanel::DrawEnvironment(Environment& environment, const EditorContext& context) {
   EditResult result;

   std::size_t environmentCount = 0;
   context.scene.Each<const Environment>([&](Entity, const Environment&) {
      ++environmentCount;
   });
   if (environmentCount > 1) {
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextWrapped("The scene has %zu environments, but only one is used. Remove the others.", environmentCount);
   }

   const PropertyTable table("Environment");
   if (!table) {
      return result;
   }

   const AssetDatabase& assets = context.assetDatabase;
   std::string preview = "None (simple sky)";
   if (!environment.Panorama.IsNull()) {
      const AssetInfo* asset = assets.FindAsset(environment.Panorama);
      preview = asset ? asset->name : std::format("Missing {}", environment.Panorama);
   }
   {
      const ScopedId id("Panorama");
      Widgets::Row("Panorama");
      bool isChanged = false;
      if (ImGui::BeginCombo("##Value", preview.c_str())) {
         if (ImGui::Selectable("None (simple sky)", environment.Panorama.IsNull())) {
            environment.Panorama = {};
            isChanged = true;
         }
         for (const AssetSource& source : assets.GetSources()) {
            for (const AssetInfo& asset : source.assets) {
               if (asset.type != AssetType::Environment) {
                  continue;
               }
               const ScopedId assetId(&asset);
               if (ImGui::Selectable(asset.name.c_str(), asset.id == environment.Panorama)) {
                  environment.Panorama = asset.id;
                  isChanged = true;
               }
               ImGui::SetItemTooltip("%s", ToUtf8(source.path).c_str());
            }
         }
         ImGui::EndCombo();
      }
      if (ImGui::BeginDragDropTarget()) {
         if (const std::optional<AssetId> dropped = AcceptAssetDrop(assets, AssetType::Environment)) {
            environment.Panorama = *dropped;
            isChanged = true;
         }
         ImGui::EndDragDropTarget();
      }
      ImGui::SetItemTooltip("An HDR panorama from the project, or none for a simple sky. Drag one here from the asset browser.");
      // Choosing is a single click, so it is a whole edit at once.
      result |= EditResult{.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
   }

   if (environment.Panorama.IsNull()) {
      result |= Widgets::LinearColor("Sky Color", environment.SkyColor);
      result |= Widgets::LinearColor("Ground Color", environment.GroundColor);
   }

   // Like a light's intensity, this spans orders of magnitude (a dim interior's surroundings
   // are tens of cd/m^2, a clear sky thousands), so the drag speed follows the value.
   result |= Widgets::Float("Intensity", environment.Intensity, {.speed = std::max(environment.Intensity * 0.005f, 0.01f), .min = 0.0f, .max = 1e6f, .format = "%.1f cd/m\xC2\xB2"});
   ImGui::SetItemTooltip("The luminance of a value of 1 in the panorama, or of the sky colors.");
   result |= Widgets::Checkbox("Show Background", environment.IsBackgroundVisible);
   return result;
}


// A button that lists the registered components the entity does not have yet, and adds the
// one chosen, with its default values. Core components are never listed, since every entity
// has them, and nor is Name, which the heading adds.
const ComponentDescription* PropertiesPanel::DrawAddComponent(const EditorContext& context) {
   const float width = ImGui::GetContentRegionAvail().x;
   if (ImGui::Button("Add Component", {width, 0.0f})) {
      ImGui::OpenPopup("AddComponent");
   }
   if (!ImGui::BeginPopup("AddComponent")) {
      return nullptr;
   }
   const ComponentDescription* added = nullptr;
   bool isAnyListed = false;
   for (const ComponentDescription& description : context.components.GetComponents()) {
      if (description.isCore || description.type == typeid(Name) || description.has(context.scene, context.selection)) {
         continue;
      }
      isAnyListed = true;
      if (ImGui::MenuItem(description.label.c_str())) {
         description.add(context.scene, context.selection);
         added = &description;
      }
   }
   if (!isAnyListed) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextUnformatted("The entity has every component");
   }
   ImGui::EndPopup();
   return added;
}

}
