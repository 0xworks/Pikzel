#include "PikzelImGui/FieldWidgets.h"
#include "Pikzel/Asset/PrimitiveMeshes.h"
#include "Pikzel/Core/Reflection.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelImGui/AssetDragDrop.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"

#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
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
// angles give the same rotation. See RotationEditor for why that matters.
rtm::quatf
FromEulerDegrees(const std::array<float, 3>& degrees) {
   const rtm::quatf x = rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), degrees[0] / s_DegreesPerRadian);
   const rtm::quatf y = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), degrees[1] / s_DegreesPerRadian);
   const rtm::quatf z = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 0.0f, 1.0f), degrees[2] / s_DegreesPerRadian);
   return rtm::quat_normalize(rtm::quat_mul(rtm::quat_mul(x, y), z));
}


std::array<float, 3>
ToEulerDegrees(const rtm::quatf& rotation) {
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
std::array<float, 4>
QuatToArray(const rtm::quatf& rotation) {
   std::array<float, 4> result = {};
   rtm::quat_store(rotation, result.data());
   return result;
}


std::array<float, 3>
ToArray(const rtm::vector4f& vector) {
   std::array<float, 3> result = {};
   rtm::vector_store3(vector, result.data());
   return result;
}


std::string
ToUtf8(const std::filesystem::path& path) {
   const std::u8string text = path.generic_u8string();
   return {text.begin(), text.end()};
}

}


// ImGui formats are printf formats, so a % in the unit is doubled to print as itself.
std::string
MakeFloatFormat(const std::string_view unit) {
   return MakeNumberFormat("%.3f", unit);
}


std::string
MakeNumberFormat(const std::string_view number, const std::string_view unit) {
   std::string format(number);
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


EditResult
RotationEditor::Edit(const char* label, rtm::quatf& rotation) {
   const ScopedId id(label);
   Widgets::Row(label);
   return EditValue(rotation);
}


EditResult
RotationEditor::EditValue(rtm::quatf& rotation) {
   if (&rotation != m_Source || QuatToArray(rotation) != m_Rotation) {
      m_Source = &rotation;
      m_Rotation = QuatToArray(rotation);
      m_Degrees = ToEulerDegrees(rotation);
   }
   const EditResult result = Widgets::Vec3Value(m_Degrees, 0.0f, {.speed = 0.5f, .format = "%.1f\xC2\xB0"});
   if (result) {
      rotation = FromEulerDegrees(m_Degrees);
      m_Rotation = QuatToArray(rotation);
   }
   return result;
}


namespace {

// An asset reference (FieldHint::Asset) shows the asset's name, with its id in a tooltip. One
// the project has no compiled asset for (its source was deleted, or failed to compile) is shown
// as missing. Any other Guid is shown as it is.
//
// An editable asset reference takes any asset dropped on it, unless the field names the type of
// asset it wants (FieldSettings::assetType). Whatever reads it checks the asset anyway, as the
// animation graph compiler and the animation system check a clip. One that names a type is also
// chosen from a combo box of the project's assets of that type, by name.
EditResult
DrawAssetCombo(const char* label, Guid& id, const FieldSettings& settings, const AssetDatabase& assets) {
   const ScopedId rowId(label);
   Widgets::Row(label);
   ImGui::SetNextItemWidth(-FLT_MIN);
   return AssetComboValue(id, settings.assetType, assets);
}

}


EditResult
AssetComboValue(Guid& id, const std::string_view assetType, const AssetDatabase& assets) {
   const AssetInfo* current = id.IsNull() ? nullptr : assets.FindAsset(id);
   const std::string preview = id.IsNull() ? std::string("None") : (current != nullptr ? current->name : std::format("Missing {}", id));
   bool isChanged = false;
   if (ImGui::BeginCombo("##Value", preview.c_str(), ImGuiComboFlags_HeightLarge)) {
      if (ImGui::Selectable("None", id.IsNull())) {
         id = {};
         isChanged = true;
      }
      std::vector<const AssetInfo*> choices;
      for (const AssetSource& source : assets.GetSources()) {
         for (const AssetInfo& asset : source.assets) {
            if (GetAssetTypeName(asset.type) == assetType) {
               choices.push_back(&asset);
            }
         }
      }
      std::ranges::sort(choices, {}, &AssetInfo::name);
      for (const AssetInfo* asset : choices) {
         const ScopedId assetId(asset);
         if (ImGui::Selectable(asset->name.c_str(), asset->id == id)) {
            id = asset->id;
            isChanged = true;
         }
      }
      ImGui::EndCombo();
   }
   if (current != nullptr) {
      ImGui::SetItemTooltip("%s %s", GetAssetTypeName(current->type).data(), std::format("{}", id).c_str());
   }
   if (ImGui::BeginDragDropTarget()) {
      if (const std::optional<AssetId> dropped = AcceptAssetDrop(assets, std::nullopt)) {
         const AssetInfo* asset = assets.FindAsset(*dropped);
         if (asset != nullptr && GetAssetTypeName(asset->type) == assetType) {
            id = *dropped;
            isChanged = true;
         }
      }
      ImGui::EndDragDropTarget();
   }
   // A choice or a drop is a whole edit at once.
   return {.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
}


namespace {


EditResult
DrawGuid(const char* label, Guid& id, const FieldSettings& settings, const AssetDatabase* assets) {
   if (settings.hint == FieldHint::Asset && !settings.assetType.empty() && assets != nullptr && settings.isEditable) {
      return DrawAssetCombo(label, id, settings, *assets);
   }
   if (id.IsNull()) {
      Widgets::Text(label, "None");
   } else if (settings.hint != FieldHint::Asset || assets == nullptr) {
      Widgets::Text(label, std::format("{}", id));
   } else if (const AssetInfo* asset = assets->FindAsset(id)) {
      Widgets::Text(label, asset->name);
      ImGui::SetItemTooltip("%s %s", GetAssetTypeName(asset->type).data(), std::format("{}", id).c_str());
   } else if (const std::optional<std::string_view> primitive = FindPrimitiveAssetName(id)) {
      // Built-in primitives are generated in memory, not imported, so the database has no entry.
      Widgets::Text(label, std::string(*primitive));
      ImGui::SetItemTooltip("Built-in primitive %s", std::format("{}", id).c_str());
   } else {
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      Widgets::Text(label, std::format("Missing {}", id));
   }
   if (settings.hint != FieldHint::Asset || assets == nullptr || !settings.isEditable) {
      return {};
   }
   bool isChanged = false;
   if (ImGui::BeginDragDropTarget()) {
      if (const std::optional<AssetId> dropped = AcceptAssetDrop(*assets, std::nullopt)) {
         id = *dropped;
         isChanged = true;
      }
      ImGui::EndDragDropTarget();
   }
   if (ImGui::BeginPopupContextItem("Asset")) {
      if (ImGui::MenuItem("Clear", nullptr, false, !id.IsNull())) {
         id = {};
         isChanged = true;
      }
      ImGui::EndPopup();
   }
   // A drop or a click is a whole edit at once.
   return {.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
}

}


EditResult
DrawField(const FieldDescription& field, void* object, RotationEditor& rotations, const AssetDatabase* assets) {
   const FieldSettings& settings = field.settings;
   const char* label = field.label.c_str();
   const Widgets::FloatSettings floatSettings = {
      .speed = settings.speed > 0.0f ? settings.speed : Widgets::FloatSettings{}.speed,
      .min = settings.min,
      .max = settings.max,
      .isLogarithmic = settings.isLogarithmic,
   };
   const std::string format = MakeFloatFormat(settings.unit);
   // On the field's first row; set even when empty, so that a list's tooltip is not taken by its
   // first element's row.
   Widgets::SetNextRowTooltip(settings.tooltip);

   ImGui::BeginDisabled(!settings.isEditable);
   EditResult result;
   switch (field.type) {
      case FieldType::Bool:
         result = Widgets::Checkbox(label, field.Get<bool>(object));
         break;

      case FieldType::Float: {
         float& value = field.Get<float>(object);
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
         result = Widgets::Uint32(label, field.Get<uint32_t>(object));
         break;

      case FieldType::String:
         if (settings.isEditable) {
            result = Widgets::InputText(label, field.Get<std::string>(object));
         } else {
            Widgets::Text(label, field.Get<std::string>(object));
         }
         break;

      case FieldType::Path: {
         std::filesystem::path& path = field.Get<std::filesystem::path>(object);
         std::string text = ToUtf8(path);
         if (!settings.isEditable) {
            Widgets::Text(label, text);
         } else if ((result = Widgets::InputText(label, text))) {
            path = std::filesystem::path(std::u8string(text.begin(), text.end()));
         }
         break;
      }

      case FieldType::Guid:
         result = DrawGuid(label, field.Get<Guid>(object), settings, assets);
         break;

      // These widgets know nothing of scenes, so an Id, even an entity reference
      // (FieldHint::Entity), is shown as it is. A tool that has the scene, such as the
      // editor's properties panel, draws its own row that names the entity and chooses another.
      case FieldType::Id: {
         const Id id = field.Get<Id>(object);
         Widgets::Text(label, id.Value == 0 ? std::string("None") : std::format("{}", id));
         break;
      }

      case FieldType::Float3: {
         std::array<float, 3>& value = field.Get<std::array<float, 3>>(object);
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
         result = Widgets::OptionalFloat(label, field.Get<std::optional<float>>(object), valueWhenSet, withFormat);
         break;
      }

      case FieldType::Vector3: {
         rtm::vector4f& vector = field.Get<rtm::vector4f>(object);
         std::array<float, 3> value = ToArray(vector);
         if ((result = Widgets::Vec3(label, value, 0.0f, floatSettings))) {
            vector = rtm::vector_load3(value.data());
         }
         break;
      }

      case FieldType::Quaternion:
         result = rotations.Edit(label, field.Get<rtm::quatf>(object));
         break;

      // A row per name. Names are neither added nor removed here: what they may be depends on
      // something these widgets know nothing of (a graph's inputs, say), so a tool that knows
      // draws its own rows, as the editor's properties panel does for an Animator's inputs.
      case FieldType::FloatMap: {
         auto& numbers = field.Get<std::map<std::string, float>>(object);
         if (numbers.empty()) {
            Widgets::Text(label, std::string("None"));
         }
         for (auto& [name, number] : numbers) {
            const ScopedId id(name.c_str());
            result |= Widgets::Float(std::format("{}: {}", label, name).c_str(), number, floatSettings);
         }
         break;
      }

      case FieldType::GuidMap: {
         auto& ids = field.Get<std::map<std::string, Guid>>(object);
         if (ids.empty()) {
            Widgets::Text(label, std::string("None"));
         }
         for (auto& [name, guid] : ids) {
            const ScopedId id(name.c_str());
            result |= DrawGuid(std::format("{}: {}", label, name).c_str(), guid, settings, assets);
         }
         break;
      }

      // As for a single Id, shown as they are: a tool that has the scene draws its own rows.
      case FieldType::IdMap: {
         const auto& ids = field.Get<std::map<std::string, Id>>(object);
         if (ids.empty()) {
            Widgets::Text(label, std::string("None"));
         }
         for (const auto& [name, id] : ids) {
            Widgets::Text(std::format("{}: {}", label, name).c_str(), id.Value == 0 ? std::string("None") : std::format("{}", id));
         }
         break;
      }

      case FieldType::Vector3Map: {
         auto& vectors = field.Get<std::map<std::string, rtm::vector4f>>(object);
         if (vectors.empty()) {
            Widgets::Text(label, std::string("None"));
         }
         for (auto& [name, vector] : vectors) {
            const ScopedId id(name.c_str());
            std::array<float, 3> value = ToArray(vector);
            const EditResult edit = Widgets::Vec3(std::format("{}: {}", label, name).c_str(), value, 0.0f, floatSettings);
            if (edit) {
               vector = rtm::vector_load3(value.data());
            }
            result |= edit;
         }
         break;
      }

      case FieldType::QuaternionMap: {
         auto& values = field.Get<std::map<std::string, rtm::quatf>>(object);
         if (values.empty()) {
            Widgets::Text(label, std::string("None"));
         }
         for (auto& [name, rotation] : values) {
            const ScopedId id(name.c_str());
            result |= rotations.Edit(std::format("{}: {}", label, name).c_str(), rotation);
         }
         break;
      }

      // A row per field of each element, labelled with the element's index. As with the maps,
      // elements are neither added nor removed here: a list may stand for something else (a
      // node's pin list, whose links must follow its elements), so the tool that owns the list
      // draws the buttons that change its length.
      case FieldType::List: {
         const std::size_t count = field.GetListSize(object);
         if (count == 0) {
            Widgets::Text(label, std::string("None"));
         }
         for (std::size_t i = 0; i < count; ++i) {
            const ScopedId id(static_cast<int>(i));
            void* element = field.GetListElement(object, i);
            for (const FieldDescription& elementField : field.elementFields) {
               FieldDescription labelled = elementField;
               labelled.label = std::format("{} {}: {}", label, i, elementField.label);
               result |= DrawField(labelled, element, rotations, assets);
            }
         }
         break;
      }

      case FieldType::Enum: {
         // The combo box lists the enum's values by name, in the order they were described.
         std::vector<const char*> names;
         std::vector<std::string> nameStorage;
         nameStorage.reserve(settings.enumValues.size());
         int index = -1;
         const int64_t current = field.GetEnum(object);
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
            field.SetEnum(object, settings.enumValues[static_cast<std::size_t>(index)].value);
         }
         break;
      }

      // What the object holds is known only to its owner (a Script's fields, say), which draws
      // its own rows: here it is shown as it is.
      case FieldType::JsonObject: {
         const std::string& text = field.Get<std::string>(object);
         Widgets::Text(label, text.empty() ? std::string("{}") : text);
         break;
      }
   }
   ImGui::EndDisabled();
   return result;
}

}
