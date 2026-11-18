#include "PikzelEd/Panels/PropertiesPanel.h"
#include "Pikzel/Animation/AnimationGraphInstance.h"
#include "Pikzel/Asset/AssetDatabase.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Physics/CollisionLayers.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/AnimationSystem.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/Environment.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Socket.h"
#include "Pikzel/Scene/MeshBounds.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/Panels/AssetBrowserPanel.h"
#include "PikzelImGui/FieldWidgets.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

// Fits collider around the meshes of the selected entity and its descendants, in their bind pose
// (see ComputeMeshBounds and FitCollider). Returns whether there were any to fit it to.
bool FitColliderToMeshes(const EditorContext& context, Collider& collider) {
   const std::optional<BoundingBox> bounds = ComputeMeshBounds(context.scene, context.selection, context.assetManager);
   if (!bounds) {
      return false;
   }
   FitCollider(collider, bounds->min, bounds->max, context.scene.ComputeWorldTransform(context.selection).Scale);
   return true;
}


std::array<float, 3> ToArray(const rtm::vector4f& vector) {
   std::array<float, 3> result = {};
   rtm::vector_store3(vector, result.data());
   return result;
}


rtm::vector4f ToVector(const std::array<float, 3>& value) {
   return rtm::vector_load3(value.data());
}


// A Vector3 or Quaternion graph input's value as four floats (see AnimationVectorInput). Two
// names, as rtm::vector4f and rtm::quatf can be the same type.
std::array<float, 4> Vector3ToArray(const rtm::vector4f& vector) {
   return {rtm::vector_get_x(vector), rtm::vector_get_y(vector), rtm::vector_get_z(vector), 0.0f};
}


std::array<float, 4> QuaternionToArray(const rtm::quatf& rotation) {
   std::array<float, 4> result = {};
   rtm::quat_store(rotation, result.data());
   return result;
}


std::string ToUtf8(const std::filesystem::path& path) {
   const std::u8string text = path.generic_u8string();
   return {text.begin(), text.end()};
}


// An asset as a combo box shows it: its name, none if the id is null, or as missing if the project
// has no asset with the id.
std::string DescribeAsset(const AssetDatabase& assets, const AssetId id, const char* none) {
   if (id.IsNull()) {
      return std::string(none);
   }
   const AssetInfo* asset = assets.FindAsset(id);
   return asset ? asset->name : std::format("Missing {}", id);
}


// The skeleton asset the Animator on entity plays, if it has one the project knows.
const AssetInfo* FindAnimatedSkeletonAsset(const Scene& scene, const AssetDatabase& assets, const Entity entity) {
   const Entity skeletonEntity = FindAnimatedSkeleton(scene, entity);
   return skeletonEntity.IsNull() ? nullptr : assets.FindAsset(scene.Get<SkeletonPose>(skeletonEntity).Skeleton);
}


// A combo box, in the current row's value cell, choosing a clip, or none. The clips imported from
// the same model as skeleton come first, as they were made for it; then those of other models,
// which the animation system retargets to the skeleton (see Animation/Retarget.h), with the file
// each comes from. Which skeleton a clip was made for is not known without loading it, so its
// model stands in for it. A clip dropped from the asset browser is taken too. Returns whether the
// clip changed.
bool ChooseClip(AssetId& clip, const char* none, const AssetInfo* skeleton, const AssetDatabase& assets) {
   bool isChanged = false;
   const auto choose = [&](const AssetInfo& asset, const std::string& label) {
      const ScopedId assetId(&asset);
      if (ImGui::Selectable(label.c_str(), asset.id == clip)) {
         clip = asset.id;
         isChanged = true;
      }
   };
   if (ImGui::BeginCombo("##Value", DescribeAsset(assets, clip, none).c_str())) {
      if (ImGui::Selectable(none, clip.IsNull())) {
         clip = {};
         isChanged = true;
      }
      const AssetId ownSource = skeleton != nullptr ? skeleton->sourceId : AssetId{};
      for (const AssetSource& source : assets.GetSources()) {
         if (source.id != ownSource) {
            continue;
         }
         for (const AssetInfo& asset : source.assets) {
            if (asset.type == AssetType::Clip) {
               choose(asset, asset.name);
            }
         }
      }
      bool hasOthers = false;
      for (const AssetSource& source : assets.GetSources()) {
         if (source.id == ownSource) {
            continue;
         }
         for (const AssetInfo& asset : source.assets) {
            if (asset.type != AssetType::Clip) {
               continue;
            }
            if (!hasOthers) {
               ImGui::SeparatorText("Retargeted from other models");
               hasOthers = true;
            }
            choose(asset, std::format("{}  ({})", asset.name, source.path.filename().string()));
         }
      }
      ImGui::EndCombo();
   }
   if (ImGui::BeginDragDropTarget()) {
      if (const std::optional<AssetId> dropped = AcceptAssetDrop(assets, AssetType::Clip)) {
         clip = *dropped;
         isChanged = true;
      }
      ImGui::EndDragDropTarget();
   }
   return isChanged;
}


// A combo choosing an entity of the scene, by Id, or none; an entity dragged from the hierarchy
// can be dropped on it too. Entities are listed by name, in the order of their names. An Id that
// names no entity (deleted since) is shown as missing, until another is chosen.
bool ChooseEntity(Id& id, const Scene& scene) {
   const Entity chosen = id.Value == 0 ? Entity{} : scene.FindEntity(id);
   const std::string preview = id.Value == 0 ? std::string("None") : (chosen.IsNull() ? std::string("<missing entity>") : GetEntityLabel(scene, chosen));
   bool isChanged = false;
   if (ImGui::BeginCombo("##Value", preview.c_str())) {
      if (ImGui::Selectable("None", id.Value == 0)) {
         id = {};
         isChanged = true;
      }
      std::vector<std::pair<std::string, Id>> entities;
      scene.Each<const Id>([&](const Entity entity, const Id& entityId) {
         entities.emplace_back(GetEntityLabel(scene, entity), entityId);
      });
      std::ranges::sort(entities, {}, &std::pair<std::string, Id>::first);
      for (const auto& [label, entityId] : entities) {
         const ScopedId selectableId(static_cast<int>(entityId.Value ^ (entityId.Value >> 32)));
         if (ImGui::Selectable(label.c_str(), entityId == id)) {
            id = entityId;
            isChanged = true;
         }
      }
      ImGui::EndCombo();
   }
   if (ImGui::BeginDragDropTarget()) {
      if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(EntityPayloadType); payload != nullptr && payload->DataSize == sizeof(Id)) {
         id = *static_cast<const Id*>(payload->Data);
         isChanged = true;
      }
      ImGui::EndDragDropTarget();
   }
   return isChanged;
}

}


PropertiesPanel::PropertiesPanel(AnimationSystem& animation, EditScriptCallback onEditScript)
: Panel("Properties")
, m_Animation(animation)
, m_OnEditScript(std::move(onEditScript)) {}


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


// Over a Camera's fields: a warning when the scene's cameras leave it unclear which one the scene
// starts with (see FindPrimaryCamera).
void PropertiesPanel::DrawPrimaryCameraWarning(const Scene& scene) {
   uint32_t cameraCount = 0;
   scene.Each<const Camera>([&](Entity, const Camera&) {
      ++cameraCount;
   });
   const uint32_t primaryCount = CountPrimaryCameras(scene);
   if (cameraCount < 2 || primaryCount == 1) {
      return;
   }
   const ScopedColor color(ImGuiCol_Text, Theme::Warning);
   if (primaryCount == 0) {
      ImGui::TextWrapped("The scene has %u cameras, and none is primary. Mark the one the scene starts with as Primary.", cameraCount);
   } else {
      ImGui::TextWrapped("%u cameras are marked Primary, but the scene starts with only one. Clear Primary on the others.", primaryCount);
   }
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
   if (description.type == typeid(Socket)) {
      return DrawSocket(*static_cast<Socket*>(component), context);
   }
   if (description.type == typeid(Camera)) {
      DrawPrimaryCameraWarning(context.scene);
      return DrawFields(description, component, context);
   }
   if (description.type == typeid(Collider)) {
      return DrawCollider(description, *static_cast<Collider*>(component), context);
   }
   if (description.type == typeid(CharacterController)) {
      return DrawCharacterController(description, *static_cast<CharacterController*>(component), context);
   }
   if (description.type == typeid(Animator)) {
      Animator& animator = *static_cast<Animator*>(component);
      EditResult result = DrawAnimator(animator, context);
      result |= DrawGraphInputs(animator, context);
      return result;
   }

   return DrawFields(description, component, context);
}


namespace {

// A collision layer, chosen by name from the project's layers. A layer the project no longer has
// is shown as such, and acts as Default (see CollisionLayers::Resolve).
EditResult DrawCollisionLayer(const char* label, uint32_t& layer, const CollisionLayers& layers) {
   std::vector<std::string> names(layers.names.begin(), layers.names.begin() + layers.GetLayerCount());
   if (layer >= layers.GetLayerCount()) {
      names.push_back(std::format("<missing layer {}>", layer));
   }
   std::vector<const char*> items;
   for (const std::string& name : names) {
      items.push_back(name.c_str());
   }
   int index = layer < layers.GetLayerCount() ? static_cast<int>(layer) : static_cast<int>(items.size()) - 1;
   EditResult result = Widgets::Combo(label, index, items);
   if (result && index >= 0 && static_cast<uint32_t>(index) < layers.GetLayerCount()) {
      layer = static_cast<uint32_t>(index);
   } else {
      result = {};
   }
   return result;
}


// A script class, chosen by name from the classes in the project's scripts (see
// Scripting/ScriptSystem.h), or none. A class the scripts no longer have, as after it is renamed,
// is shown as such, and kept until another is chosen, so that the name can be put right in the
// scripts instead.
EditResult DrawScriptClass(const char* label, std::string& className, const std::vector<std::string>& classes) {
   std::vector<const char*> items = {"<none>"};
   for (const std::string& name : classes) {
      items.push_back(name.c_str());
   }
   const auto found = std::ranges::find(classes, className);
   std::string missing;
   int index = 0;
   if (found != classes.end()) {
      index = static_cast<int>(found - classes.begin()) + 1;
   } else if (!className.empty()) {
      missing = std::format("{} <missing>", className);
      items.push_back(missing.c_str());
      index = static_cast<int>(items.size()) - 1;
   }
   EditResult result = Widgets::Combo(label, index, items);
   if (result && index == 0) {
      className.clear();
   } else if (result && static_cast<size_t>(index) <= classes.size()) {
      className = classes[static_cast<size_t>(index) - 1];
   } else {
      result = {};
   }
   if (classes.empty()) {
      ImGui::SetItemTooltip("No script classes: the project has no scripts, or they have not built. Classes are public subclasses of Pikzel.Script in the project's Scripts folder.");
   }
   return result;
}

}


EditResult PropertiesPanel::DrawFields(const ComponentDescription& description, void* component, const EditorContext& context) {
   EditResult result;
   const PropertyTable table(description.label.c_str());
   if (!table) {
      return result;
   }
   for (const FieldDescription& field : description.fields) {
      if (field.type == FieldType::Id && field.settings.hint == FieldHint::Entity && field.settings.isEditable) {
         const ScopedId id(field.label.c_str());
         Widgets::Row(field.label.c_str());
         const bool isChanged = ChooseEntity(field.Get<Id>(component), context.scene);
         result |= EditResult{.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
         continue;
      }
      if (field.type == FieldType::Uint32 && field.settings.hint == FieldHint::CollisionLayer && field.settings.isEditable) {
         result |= DrawCollisionLayer(field.label.c_str(), field.Get<uint32_t>(component), context.collisionLayers);
         continue;
      }
      if (field.type == FieldType::String && field.settings.hint == FieldHint::ScriptClass && field.settings.isEditable) {
         std::string& className = field.Get<std::string>(component);
         result |= DrawScriptClass(field.label.c_str(), className, context.scriptClasses);
         const ScopedId id("EditScript");
         Widgets::Row("");
         const ScopedDisabled disabled(className.empty());
         if (ImGui::Button("Edit Script")) {
            m_OnEditScript(className);
         }
         ImGui::SetItemTooltip("Open the class's source in the code editor (Scripts > Code Editor)");
         continue;
      }
      result |= DrawField(field, component, m_RotationEditor, &context.assetDatabase);
   }
   return result;
}


// A Collider's fields, refitted around the entity's meshes when its shape changes, as a new
// Collider is (see DrawAddComponent): a box's half extents say nothing about the radius of a
// capsule around the same model. Fit to Meshes refits it on request, after the model's pose or
// the collider's fields have changed.
EditResult PropertiesPanel::DrawCollider(const ComponentDescription& description, Collider& collider, const EditorContext& context) {
   const ColliderShape shape = collider.Shape;
   EditResult result = DrawFields(description, &collider, context);
   if (collider.Shape != shape) {
      FitColliderToMeshes(context, collider);
   }
   if (ImGui::Button("Fit to Meshes", {ImGui::GetContentRegionAvail().x, 0.0f}) && FitColliderToMeshes(context, collider)) {
      result |= EditResult{.isChanged = true, .isStarted = true, .isFinished = true};
   }
   ImGui::SetItemTooltip("Sizes and centres the shape around the meshes of this entity and the entities below it, in their bind pose.");
   return result;
}


// A CharacterController's fields, with Fit to Model, which sizes its capsule as a new controller
// is sized (see DrawAddComponent), and a warning when, as last fitted, the model's feet were not
// at the entity's origin. The capsule has no offset, since the origin is where the character
// stands, so such a model would float or sink, and only moving its meshes fixes that.
EditResult PropertiesPanel::DrawCharacterController(const ComponentDescription& description, CharacterController& controller, const EditorContext& context) {
   EditResult result = DrawFields(description, &controller, context);
   if (ImGui::Button("Fit to Model", {ImGui::GetContentRegionAvail().x, 0.0f}) && FitCharacter(context, controller)) {
      result |= EditResult{.isChanged = true, .isStarted = true, .isFinished = true};
   }
   ImGui::SetItemTooltip("Sizes the capsule to the meshes of this entity and the entities below it, in their bind pose: as tall as the model, and as thick as its body.");

   // A couple of centimetres is lost in the ground, or in the gap the eye allows between feet and
   // the floor.
   constexpr float tolerance = 0.02f;
   if (m_FootOffset && m_FootOffset->entity == context.selection && std::abs(m_FootOffset->offset) > tolerance) {
      const float offset = m_FootOffset->offset;
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextWrapped("The model's feet are %.0f cm %s this entity's origin, which is where the character stands, so it will %s. Move its meshes (the entities below this one) to put its feet at the origin, then fit it again.", 100.0f * std::abs(offset), offset > 0.0f ? "above" : "below", offset > 0.0f ? "float above the ground" : "sink into the ground");
   }
   return result;
}


// Sizes the selected entity's character capsule to its meshes (see FitCharacterController), and
// remembers where the model's feet were, for the warning. Measuring loads each mesh asset, too slow
// to repeat every frame, so the warning is as of the last fit. Returns whether there were meshes
// to fit it to.
bool PropertiesPanel::FitCharacter(const EditorContext& context, CharacterController& controller) {
   const std::optional<BoundingBox> bounds = ComputeMeshBounds(context.scene, context.selection, context.assetManager);
   if (!bounds) {
      m_FootOffset.reset();
      return false;
   }
   const rtm::vector4f scale = context.scene.ComputeWorldTransform(context.selection).Scale;
   FitCharacterController(controller, bounds->min, bounds->max, scale);
   m_FootOffset = FootOffset{.entity = context.selection, .offset = GetCharacterFootOffset(bounds->min, scale)};
   return true;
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

   result |= m_RotationEditor.Edit("Rotation", transform.Rotation);

   // Unlike the generated rows, scale resets to 1 rather than 0, which is what makes
   // Transform worth a hand-written section.
   std::array<float, 3> scale = ToArray(transform.Scale);
   if (const EditResult edit = Widgets::Vec3("Scale", scale, 1.0f); edit) {
      transform.Scale = ToVector(scale);
      result |= edit;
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


// The joint is chosen from the parent's skeleton, the one the Socket attaches to, once it has
// loaded. Until then, or with no skeleton on the parent, the name is typed, and a warning says
// why the entity is placed as an ordinary child.
EditResult PropertiesPanel::DrawSocket(Socket& socket, const EditorContext& context) {
   EditResult result;
   const PropertyTable table("Socket");
   if (!table) {
      return result;
   }

   const Scene& scene = context.scene;
   const Entity parent = scene.GetParent(context.selection);
   const SkeletonPose* pose = parent.IsNull() ? nullptr : scene.TryGet<SkeletonPose>(parent);
   const SkeletonAsset* skeleton = pose == nullptr ? nullptr : m_Animation.FindSkeleton(pose->Skeleton);
   const AssetId skeletonId = skeleton == nullptr ? AssetId{} : pose->Skeleton;
   if (skeletonId != m_SocketJointsSkeleton) {
      m_SocketJointsSkeleton = skeletonId;
      m_SocketJoints = skeleton == nullptr ? std::vector<JointListEntry>{} : MakeJointList(skeleton->skeleton);
   }

   if (pose == nullptr) {
      const ScopedColor warning(ImGuiCol_Text, Theme::Warning);
      Widgets::Text("Skeleton", "None on the parent");
      ImGui::SetItemTooltip("A Socket attaches its entity to a joint of the skeleton (SkeletonPose) on its parent. Without one, the entity is placed as an ordinary child.");
   } else {
      Widgets::Text("Skeleton", std::format("{} (on {})", DescribeAsset(context.assetDatabase, pose->Skeleton, "None"), GetEntityLabel(scene, parent)));
   }

   if (skeleton == nullptr) {
      result = Widgets::InputText("Joint", socket.Joint);
   } else {
      const ScopedId id("Joint");
      Widgets::Row("Joint");
      result = JointCombo(socket.Joint, m_SocketJoints, m_JointSearch, std::format("The parent's skeleton has no joint named '{}', so the entity is placed as an ordinary child", socket.Joint));
   }
   return result;
}


// The clip is chosen from any in the project, those imported with the skeleton the Animator plays
// (its SkeletonPose's) first, and others retargeted to it (see ChooseClip). The skeleton is shown,
// to say which clips are its own, but not chosen: it is found below the Animator (see
// FindAnimatedSkeleton).
EditResult PropertiesPanel::DrawAnimator(Animator& animator, const EditorContext& context) {
   EditResult result;
   const PropertyTable table("Animator");
   if (!table) {
      return result;
   }

   const AssetDatabase& assets = context.assetDatabase;
   const auto describe = [&](const AssetId id, const char* none) {
      return DescribeAsset(assets, id, none);
   };
   const Scene& scene = context.scene;
   const Entity skeletonEntity = FindAnimatedSkeleton(scene, context.selection);
   const AssetId skeletonId = skeletonEntity.IsNull() ? AssetId{} : scene.Get<SkeletonPose>(skeletonEntity).Skeleton;
   const AssetInfo* skeleton = assets.FindAsset(skeletonId);
   if (skeletonEntity.IsNull()) {
      const ScopedColor warning(ImGuiCol_Text, Theme::Warning);
      Widgets::Text("Skeleton", "None below this entity");
   } else {
      Widgets::Text("Skeleton", skeletonEntity == context.selection ? describe(skeletonId, "None") : std::format("{} (on {})", describe(skeletonId, "None"), GetEntityLabel(scene, skeletonEntity)));
   }
   ImGui::SetItemTooltip("The skeleton this Animator plays: the SkeletonPose on this entity, or the first one below it.");

   // Any graph in the project is offered: which skeletons a graph suits depends on the clips in
   // it, and the animation system reports a clip that does not fit when the graph plays.
   {
      const ScopedId id("Graph");
      Widgets::Row("Graph");
      bool isChanged = false;
      if (ImGui::BeginCombo("##Value", describe(animator.Graph, "None (play the clip)").c_str())) {
         if (ImGui::Selectable("None (play the clip)", animator.Graph.IsNull())) {
            animator.Graph = {};
            isChanged = true;
         }
         for (const AssetSource& source : assets.GetSources()) {
            for (const AssetInfo& asset : source.assets) {
               if (asset.type != AssetType::AnimationGraph) {
                  continue;
               }
               const ScopedId assetId(&asset);
               if (ImGui::Selectable(asset.name.c_str(), asset.id == animator.Graph)) {
                  animator.Graph = asset.id;
                  isChanged = true;
               }
            }
         }
         ImGui::EndCombo();
      }
      if (ImGui::BeginDragDropTarget()) {
         if (const std::optional<AssetId> dropped = AcceptAssetDrop(assets, AssetType::AnimationGraph)) {
            animator.Graph = *dropped;
            isChanged = true;
         }
         ImGui::EndDragDropTarget();
      }
      ImGui::SetItemTooltip("An animation graph to play. With one, the clip below is not used. Its graph inputs are shown below once it has loaded.");
      result |= EditResult{.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
   }

   // With a graph, the clip and looping are the graph's business, and are shown disabled.
   ImGui::BeginDisabled(!animator.Graph.IsNull());
   {
      const ScopedId id("Clip");
      Widgets::Row("Clip");
      const bool isChanged = ChooseClip(animator.Clip, "None (rest pose)", skeleton, assets);
      ImGui::SetItemTooltip("A clip made for the skeleton, or none for its rest pose. Double-click a clip in the asset browser to look at it closely in the clip viewer.");
      // Choosing is a single click, so it is a whole edit at once.
      result |= EditResult{.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
   }

   result |= Widgets::Checkbox("Loop", animator.IsLooping);
   ImGui::EndDisabled();

   result |= Widgets::Float("Speed", animator.Speed, {.speed = 0.01f, .min = -10.0f, .max = 10.0f, .format = "%.2fx"});
   ImGui::SetItemTooltip("1 plays the clip, or the graph, as authored; a negative speed plays it backwards.");

   result |= Widgets::Checkbox("Apply Root Motion", animator.IsRootMotionApplied);
   ImGui::SetItemTooltip("Whether the animation's root motion moves the entity in play mode. Off, clips play in place and gameplay moves the character (see PlayerCharacter's Speed Input Source).");
   return result;
}


// The values the Animator gives its graph's inputs, which are part of the Animator: saved with
// the scene, and undone like any other edit. The graph's inputs are listed once it has loaded
// (they come from the compiled graph, through the character's instance of it), each showing the
// Animator's value, or the graph's default, muted, if the Animator has none. Editing a default
// gives the Animator a value of its own; Reset removes it, so the input follows the graph's
// default again, even if the default later changes. Clip inputs are listed after the numbers,
// each choosing a clip as the Animator's own Clip does.
//
// Values the Animator has for inputs the graph does not (renamed or removed since, or the graph
// is not loaded yet) are listed after them, to be removed, rather than dropped quietly: undoing
// a rename in the graph brings them back into use.
EditResult PropertiesPanel::DrawGraphInputs(Animator& animator, const EditorContext& context) {
   EditResult result;
   // Without a graph there are no inputs to give values to. Any values the Animator has are kept
   // (and saved), for when a graph is chosen again, but not shown.
   if (animator.Graph.IsNull()) {
      return result;
   }
   const AnimationGraphInstance* instance = m_Animation.FindGraphInstance(context.scene, context.selection);
   const CompiledAnimationGraph* graph = instance != nullptr ? &instance->GetGraph() : nullptr;
   const std::span<const AnimationGraphInput> inputs = graph != nullptr ? graph->GetInputs() : std::span<const AnimationGraphInput>();
   const std::span<const std::string> clipInputs = graph != nullptr ? graph->GetClipInputs() : std::span<const std::string>();
   const std::span<const std::string> targetInputs = graph != nullptr ? graph->GetTargetInputs() : std::span<const std::string>();
   const std::span<const AnimationVectorInput> vectorInputs = graph != nullptr ? graph->GetVectorInputs() : std::span<const AnimationVectorInput>();
   const bool hasValues = !animator.Inputs.empty() || !animator.Vector3Inputs.empty() || !animator.QuaternionInputs.empty() || !animator.ClipInputs.empty() || !animator.Targets.empty();
   if (inputs.empty() && vectorInputs.empty() && clipInputs.empty() && targetInputs.empty() && !hasValues) {
      return result;
   }
   // A heading of their own, as the graph names its inputs, and one called "Speed" must not be
   // mistaken for the Animator's own Speed above.
   ImGui::SeparatorText("Graph Inputs");
   const PropertyTable table("GraphInputs");
   if (!table) {
      return result;
   }

   // Every row is a value with a button after it, at the right of the cell, whatever the width
   // of the value before it. beginRow starts the row and sizes the value to leave room for the
   // button; drawButton draws the button, a single click and so a whole edit at once.
   const float buttonWidth = ImGui::CalcTextSize("Remove").x + ImGui::GetStyle().FramePadding.x * 2.0f;
   const auto beginRow = [&](const std::string& name) {
      Widgets::Row(name.c_str());
      const float buttonX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - buttonWidth;
      ImGui::SetNextItemWidth(-(buttonWidth + ImGui::GetStyle().ItemInnerSpacing.x));
      return buttonX;
   };
   const auto drawButton = [&](const float buttonX, const char* label, const bool isEnabled) {
      ImGui::SameLine();
      ImGui::SetCursorPosX(buttonX);
      ImGui::BeginDisabled(!isEnabled);
      const bool isClicked = ImGui::Button(label, {buttonWidth, 0.0f});
      ImGui::EndDisabled();
      result |= EditResult{.isChanged = isClicked, .isStarted = isClicked, .isFinished = isClicked};
      return isClicked;
   };

   // Draws one number and reports the edit. The value is limited and shown with a unit as the
   // graph's input asks (none for a value the graph has no input for), as the graph editor shows
   // its default. A Bool input's value, held as 1 or 0, is shown as a checkbox.
   const auto drawRow = [&](const std::string& name, float& value, const AnimationGraphInput* input, const bool isMuted, const char* buttonLabel, const bool isButtonEnabled) -> bool {
      const ScopedId id(name.c_str());
      const float buttonX = beginRow(name);
      {
         std::optional<ScopedColor> muted;
         if (isMuted) {
            muted.emplace(ImGuiCol_Text, Theme::TextMuted);
         }
         if (input != nullptr && input->type == AnimationValueType::Bool) {
            bool isOn = value != 0.0f;
            const bool isChanged = ImGui::Checkbox("##Value", &isOn);
            if (isChanged) {
               value = isOn ? 1.0f : 0.0f;
            }
            result |= EditResult{.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
         } else {
            const float min = input != nullptr ? input->min : 0.0f;
            const float max = input != nullptr ? input->max : 0.0f;
            const std::string format = MakeFloatFormat(input != nullptr ? std::string_view(input->unit) : std::string_view());
            // Clamp only with limits: AlwaysClamp includes ClampZeroRange, so with none (min ==
            // max == 0) it would clamp every value to zero.
            const ImGuiSliderFlags flags = min < max ? ImGuiSliderFlags_AlwaysClamp : ImGuiSliderFlags_None;
            const bool isChanged = ImGui::DragFloat("##Value", &value, 0.01f, min, max, format.c_str(), flags);
            result |= EditResult{.isChanged = isChanged, .isStarted = ImGui::IsItemActivated(), .isFinished = ImGui::IsItemDeactivatedAfterEdit()};
         }
      }
      return drawButton(buttonX, buttonLabel, isButtonEnabled);
   };

   // Draws one Vector3 or Quaternion, held as four floats (see AnimationVectorInput), and reports
   // the edit. A Quaternion is shown as angles in degrees, as a Transform's rotation is.
   const auto drawVectorRow = [&](const std::string& name, std::array<float, 4>& value, const AnimationVectorType type, const bool isMuted, const char* buttonLabel, const bool isButtonEnabled) -> bool {
      const ScopedId id(name.c_str());
      const float buttonX = beginRow(name);
      {
         std::optional<ScopedColor> muted;
         if (isMuted) {
            muted.emplace(ImGuiCol_Text, Theme::TextMuted);
         }
         if (type == AnimationVectorType::Vector3) {
            std::array<float, 3> xyz = {value[0], value[1], value[2]};
            const EditResult edit = Widgets::Vec3Value(xyz, 0.0f, {.speed = 0.01f});
            if (edit) {
               value = {xyz[0], xyz[1], xyz[2], 0.0f};
            }
            result |= edit;
         } else {
            rtm::quatf rotation = rtm::quat_load(value.data());
            const EditResult edit = m_RotationEditor.EditValue(rotation);
            if (edit) {
               rtm::quat_store(rotation, value.data());
            }
            result |= edit;
         }
      }
      return drawButton(buttonX, buttonLabel, isButtonEnabled);
   };

   // Draws one clip, chosen from those made for the skeleton the Animator plays, and reports the
   // edit.
   const AssetInfo* skeleton = FindAnimatedSkeletonAsset(context.scene, context.assetDatabase, context.selection);
   const auto drawClipRow = [&](const std::string& name, AssetId& clip, const bool isMuted, const char* buttonLabel, const bool isButtonEnabled) -> bool {
      const ScopedId id(name.c_str());
      const float buttonX = beginRow(name);
      {
         std::optional<ScopedColor> muted;
         if (isMuted) {
            muted.emplace(ImGuiCol_Text, Theme::TextMuted);
         }
         const bool isChanged = ChooseClip(clip, "None (rest pose)", skeleton, context.assetDatabase);
         result |= EditResult{.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
      }
      return drawButton(buttonX, buttonLabel, isButtonEnabled);
   };

   // Draws one IK target, the entity it follows, and reports the edit.
   const auto drawTargetRow = [&](const std::string& name, Id& target, const bool isMuted, const char* buttonLabel, const bool isButtonEnabled) -> bool {
      const ScopedId id(name.c_str());
      const float buttonX = beginRow(name);
      {
         std::optional<ScopedColor> muted;
         if (isMuted) {
            muted.emplace(ImGuiCol_Text, Theme::TextMuted);
         }
         const bool isChanged = ChooseEntity(target, context.scene);
         result |= EditResult{.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
      }
      return drawButton(buttonX, buttonLabel, isButtonEnabled);
   };

   for (const AnimationGraphInput& input : inputs) {
      // A trigger has no value to set, only a moment to fire it in: firing it is not an edit of
      // the scene, so it is neither saved nor undone.
      if (input.type == AnimationValueType::Trigger) {
         const ScopedId id(input.name.c_str());
         Widgets::Row(input.name.c_str());
         if (ImGui::Button("Fire")) {
            animator.Triggers.push_back(input.name);
         }
         ImGui::SetItemTooltip("Fire the trigger in the next update.");
         continue;
      }
      const auto saved = animator.Inputs.find(input.name);
      const bool isSet = saved != animator.Inputs.end();
      float value = isSet ? saved->second : input.defaultValue;
      const float before = value;
      const bool isReset = drawRow(input.name, value, &input, !isSet, "Reset", isSet);
      if (input.type == AnimationValueType::Bool) {
         ImGui::SetItemTooltip("Use the graph's default (%s) again.", input.defaultValue != 0.0f ? "on" : "off");
      } else {
         ImGui::SetItemTooltip("Use the graph's default (%g) again.", input.defaultValue);
      }
      if (isReset) {
         animator.Inputs.erase(input.name);
      } else if (value != before) {
         animator.Inputs[input.name] = value;
      }
   }

   for (const AnimationVectorInput& input : vectorInputs) {
      const bool isVector3 = input.type == AnimationVectorType::Vector3;
      const auto savedVector = animator.Vector3Inputs.find(input.name);
      const auto savedRotation = animator.QuaternionInputs.find(input.name);
      const bool isSet = isVector3 ? savedVector != animator.Vector3Inputs.end() : savedRotation != animator.QuaternionInputs.end();
      std::array<float, 4> value = input.defaultValue;
      if (isSet) {
         value = isVector3 ? Vector3ToArray(savedVector->second) : QuaternionToArray(savedRotation->second);
      }
      const std::array<float, 4> before = value;
      const bool isReset = drawVectorRow(input.name, value, input.type, !isSet, "Reset", isSet);
      ImGui::SetItemTooltip("Use the graph's default again.");
      if (isReset) {
         animator.Vector3Inputs.erase(input.name);
         animator.QuaternionInputs.erase(input.name);
      } else if (value != before && isVector3) {
         animator.Vector3Inputs[input.name] = rtm::vector_load3(value.data());
      } else if (value != before) {
         animator.QuaternionInputs[input.name] = rtm::quat_load(value.data());
      }
   }

   for (std::size_t i = 0; i < clipInputs.size(); ++i) {
      const std::string& name = clipInputs[i];
      const AssetId defaultClip = graph->GetClips()[i];
      const auto saved = animator.ClipInputs.find(name);
      const bool isSet = saved != animator.ClipInputs.end();
      AssetId clip = isSet ? saved->second : defaultClip;
      const AssetId before = clip;
      const bool isReset = drawClipRow(name, clip, !isSet, "Reset", isSet);
      ImGui::SetItemTooltip("Use the graph's default (%s) again.", DescribeAsset(context.assetDatabase, defaultClip, "none").c_str());
      if (isReset) {
         animator.ClipInputs.erase(name);
      } else if (clip != before) {
         animator.ClipInputs[name] = clip;
      }
   }

   // A target has no default in the graph: until the Animator names an entity, the IK nodes
   // reaching for it do nothing.
   for (const std::string& name : targetInputs) {
      const auto saved = animator.Targets.find(name);
      const bool isSet = saved != animator.Targets.end();
      Id target = isSet ? saved->second : Id{};
      const Id before = target;
      const bool isReset = drawTargetRow(name, target, !isSet, "Reset", isSet);
      ImGui::SetItemTooltip("No target: the IK nodes reaching for it do nothing.");
      if (isReset) {
         animator.Targets.erase(name);
      } else if (target != before) {
         animator.Targets[name] = target;
      }
   }

   const char* unusedTooltip = instance != nullptr ? "The graph has no input of this name, so the value is not used. Remove it." : "Not used until the graph has loaded, and only if it has an input of this name.";
   std::optional<std::string> removed;
   for (auto& [name, value] : animator.Inputs) {
      if (std::ranges::contains(inputs, name, &AnimationGraphInput::name)) {
         continue;
      }
      if (drawRow(name, value, nullptr, true, "Remove", true)) {
         removed = name;
      }
      ImGui::SetItemTooltip("%s", unusedTooltip);
   }
   if (removed) {
      animator.Inputs.erase(*removed);
   }

   // A Vector3 or Quaternion value is used only by an input of its own type.
   const auto isVectorInput = [&](const std::string& name, const AnimationVectorType type) {
      return std::ranges::any_of(vectorInputs, [&](const AnimationVectorInput& input) {
         return input.name == name && input.type == type;
      });
   };
   std::optional<std::string> removedVector;
   for (auto& [name, vector] : animator.Vector3Inputs) {
      if (isVectorInput(name, AnimationVectorType::Vector3)) {
         continue;
      }
      std::array<float, 4> value = Vector3ToArray(vector);
      if (drawVectorRow(name, value, AnimationVectorType::Vector3, true, "Remove", true)) {
         removedVector = name;
      }
      vector = rtm::vector_load3(value.data());
      ImGui::SetItemTooltip("%s", unusedTooltip);
   }
   if (removedVector) {
      animator.Vector3Inputs.erase(*removedVector);
   }
   std::optional<std::string> removedRotation;
   for (auto& [name, rotation] : animator.QuaternionInputs) {
      if (isVectorInput(name, AnimationVectorType::Quaternion)) {
         continue;
      }
      std::array<float, 4> value = QuaternionToArray(rotation);
      if (drawVectorRow(name, value, AnimationVectorType::Quaternion, true, "Remove", true)) {
         removedRotation = name;
      }
      rotation = rtm::quat_load(value.data());
      ImGui::SetItemTooltip("%s", unusedTooltip);
   }
   if (removedRotation) {
      animator.QuaternionInputs.erase(*removedRotation);
   }

   std::optional<std::string> removedClip;
   for (auto& [name, clip] : animator.ClipInputs) {
      if (std::ranges::contains(clipInputs, name)) {
         continue;
      }
      if (drawClipRow(name, clip, true, "Remove", true)) {
         removedClip = name;
      }
      ImGui::SetItemTooltip("%s", unusedTooltip);
   }
   if (removedClip) {
      animator.ClipInputs.erase(*removedClip);
   }

   std::optional<std::string> removedTarget;
   for (auto& [name, target] : animator.Targets) {
      if (std::ranges::contains(targetInputs, name)) {
         continue;
      }
      if (drawTargetRow(name, target, true, "Remove", true)) {
         removedTarget = name;
      }
      ImGui::SetItemTooltip("%s", unusedTooltip);
   }
   if (removedTarget) {
      animator.Targets.erase(*removedTarget);
   }
   return result;
}


// A button that lists the registered components the entity does not have yet, and adds the
// one chosen, with its default values (a Collider or CharacterController is then fitted to the
// entity's meshes). Core components are never listed, since every entity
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
         // A collider or character starts out sized to the entity's meshes, rather than as a 1 m
         // box or a 1.8 m capsule, which would rarely fit a model.
         if (description.type == typeid(Collider)) {
            FitColliderToMeshes(context, context.scene.Get<Collider>(context.selection));
         } else if (description.type == typeid(CharacterController)) {
            FitCharacter(context, context.scene.Get<CharacterController>(context.selection));
         }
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
