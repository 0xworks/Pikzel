#include "PikzelEd/Panels/PropertiesPanel.h"
#include "Pikzel/Animation/AnimationGraphInstance.h"
#include "Pikzel/Asset/PrimitiveMeshes.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Physics/CollisionLayers.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/AnimationSystem.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/AudioEmitter.h"
#include "Pikzel/Scene/Components/AudioListener.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/SkyLight.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/Ragdoll.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Socket.h"
#include "Pikzel/Scene/MeshBounds.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scripting/ScriptFields.h"
#include "Pikzel/Scripting/ScriptSystem.h"
#include "Pikzel/Scene/PrefabLibrary.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelAssetPipeline/CollisionCooking.h"
#include "PikzelEd/EntityEdits.h"
#include "PikzelImGui/AssetDragDrop.h"
#include "PikzelImGui/FieldWidgets.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <imgui_stdlib.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <any>
#include <array>
#include <cfloat>
#include <cmath>
#include <exception>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

rtm::vector4f
ToVector(const std::array<float, 3>& value) {
   return rtm::vector_load3(value.data());
}


// Whether a field is a reading of runtime state, such as a joint's current length or a foot's
// ground contact, that is hidden while the scene is edited rather than played. Such a field is
// neither saved nor edited, so outside play it only ever shows its default, which tells nothing.
bool
IsHiddenReading(const FieldDescription& field, const EditorContext& context) {
   return !context.isPlaying && !field.settings.isSaved && !field.settings.isEditable;
}


// The collision mesh made from what entity draws: its own mesh's or, if the entities below it draw a
// whole model, the model's. Null if there is none, as for a built-in primitive, a skinned mesh, or the
// meshes of several models. meshBounds is the box around what it draws.
AssetId
FindCollisionMesh(const EditorContext& context, const Entity entity, const BoundingBox& meshBounds) {
   const Scene& scene = context.scene;
   const AssetDatabase& assets = context.assetDatabase;
   if (const MeshInstance* instance = scene.TryGet<MeshInstance>(entity)) {
      const AssetId id = GetCollisionMeshId(instance->Mesh);
      return assets.FindAsset(id) != nullptr ? id : AssetId{};
   }

   AssetId model;
   bool isOneModel = true;
   const auto visit = [&](this const auto& self, const Entity part) -> void {
      if (const MeshInstance* instance = scene.TryGet<MeshInstance>(part)) {
         const AssetInfo* mesh = assets.FindAsset(instance->Mesh);
         const AssetId source = mesh != nullptr ? mesh->sourceId : AssetId{};
         isOneModel = isOneModel && !source.IsNull() && (model.IsNull() || model == source);
         model = source;
      }
      scene.ForEachChild(part, self);
   };
   visit(entity);
   const AssetId id = GetCollisionMeshId(model);
   if (!isOneModel || model.IsNull() || assets.FindAsset(id) == nullptr) {
      return {};
   }

   // The whole model's collision mesh is in the model's space, so it fits only the entity the model
   // was placed as, with its parts where they were: not a part of it, nor a model that has been
   // rearranged. Comparing the boxes around the two tells.
   try {
      const AssetHandle<CollisionMeshAsset> handle = context.assetManager.Load<CollisionMeshAsset>(id);
      const CollisionMesh& mesh = handle.Wait().mesh;
      const float tolerance = 0.02f * rtm::vector_distance3(meshBounds.min, meshBounds.max);
      const bool isFitting = rtm::vector_distance3(meshBounds.min, ToVector(mesh.boundsMin)) <= tolerance && rtm::vector_distance3(meshBounds.max, ToVector(mesh.boundsMax)) <= tolerance;
      return isFitting ? id : AssetId{};
   } catch (const std::exception&) {
      // Logged by the manager.
      return {};
   }
}


// Fits collider, which is entity's, around the meshes of entity and its descendants, in their bind pose
// (see ComputeMeshBounds and FitCollider), or, for a convex hull or mesh, gives it the collision mesh
// made from them. Returns whether there were any to fit it to.
bool
FitColliderToMeshes(const EditorContext& context, const Entity entity, Collider& collider) {
   const std::optional<BoundingBox> bounds = ComputeMeshBounds(context.scene, entity, context.assetManager);
   if (!bounds) {
      return false;
   }
   if (collider.Shape == ColliderShape::ConvexHull || collider.Shape == ColliderShape::Mesh) {
      const AssetId mesh = FindCollisionMesh(context, entity, *bounds);
      if (mesh.IsNull()) {
         return false;
      }
      collider.Mesh = mesh;
      return true;
   }
   FitCollider(collider, bounds->min, bounds->max, context.scene.ComputeWorldTransform(entity).Scale);
   return true;
}


// Sizes entity's character capsule to the meshes of entity and its descendants (see
// FitCharacterController). Returns how far above its origin the model's feet are, or nothing if there
// were no meshes to fit it to.
std::optional<float>
FitCharacterToMeshes(const EditorContext& context, const Entity entity, CharacterController& controller) {
   const std::optional<BoundingBox> bounds = ComputeMeshBounds(context.scene, entity, context.assetManager);
   if (!bounds) {
      return std::nullopt;
   }
   const rtm::vector4f scale = context.scene.ComputeWorldTransform(entity).Scale;
   FitCharacterController(controller, bounds->min, bounds->max, scale);
   return GetCharacterFootOffset(bounds->min, scale);
}


std::array<float, 3>
ToArray(const rtm::vector4f& vector) {
   std::array<float, 3> result = {};
   rtm::vector_store3(vector, result.data());
   return result;
}


// A Vector3 or Quaternion graph input's value as four floats (see AnimationVectorInput). Two
// names, as rtm::vector4f and rtm::quatf can be the same type.
std::array<float, 4>
Vector3ToArray(const rtm::vector4f& vector) {
   return {rtm::vector_get_x(vector), rtm::vector_get_y(vector), rtm::vector_get_z(vector), 0.0f};
}


std::array<float, 4>
QuaternionToArray(const rtm::quatf& rotation) {
   std::array<float, 4> result = {};
   rtm::quat_store(rotation, result.data());
   return result;
}


std::string
ToUtf8(const std::filesystem::path& path) {
   const std::u8string text = path.generic_u8string();
   return {text.begin(), text.end()};
}


// An asset as a combo box shows it: its name, none if the id is null, or as missing if the project
// has no asset with the id.
std::string
DescribeAsset(const AssetDatabase& assets, const AssetId id, const char* none) {
   if (id.IsNull()) {
      return std::string(none);
   }
   const AssetInfo* asset = assets.FindAsset(id);
   return asset ? asset->name : std::format("Missing {}", id);
}


// The skeleton asset the Animator on entity plays, if it has one the project knows.
const AssetInfo*
FindAnimatedSkeletonAsset(const Scene& scene, const AssetDatabase& assets, const Entity entity) {
   const Entity skeletonEntity = FindAnimatedSkeleton(scene, entity);
   return skeletonEntity.IsNull() ? nullptr : assets.FindAsset(scene.Get<SkeletonPose>(skeletonEntity).Skeleton);
}


// A combo box, in the current row's value cell, choosing a clip, or none. The clips imported from
// the same model as skeleton come first, as they were made for it; then those of other models,
// which the animation system retargets to the skeleton (see Animation/Retarget.h), with the file
// each comes from. Which skeleton a clip was made for is not known without loading it, so its
// model stands in for it. A clip dropped from the asset browser is taken too. Returns whether the
// clip changed.
bool
ChooseClip(AssetId& clip, const char* none, const AssetInfo* skeleton, const AssetDatabase& assets) {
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
            choose(asset, std::format("{}  ({})", asset.name, Filesystem::ToUtf8(source.path.filename())));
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
// can be dropped on it too. Entities are listed by name, in the order of their names, and with
// required, only those that have that component (a dropped one is taken regardless, as the
// component may be added to it later). An Id that names no entity (deleted since) is shown as
// missing, until another is chosen.
bool
ChooseEntity(Id& id, const Scene& scene, const ComponentDescription* required = nullptr) {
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
         if (required == nullptr || required->has(scene, entity)) {
            entities.emplace_back(GetEntityLabel(scene, entity), entityId);
         }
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
: Panel("Properties", PKZL_ICON_SLIDERS_HORIZONTAL)
, m_Animation(animation)
, m_OnEditScript(std::move(onEditScript)) {}


void
PropertiesPanel::OnImGui(EditorContext& context) {
   Scene& scene = context.scene;
   const Entity entity = context.selection.GetActive();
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
   UpdateOthers(context, entity);
   const bool isEditingSeveral = !m_Others.empty();
   if (isEditingSeveral) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("%s", std::format("Editing {} entities. The values are those of {}, and " PKZL_ICON_NOT_EQUALS " marks those that differ. Changing one sets it on all of them, except the name.", m_Others.size() + 1, GetEntityLabel(scene, entity)).c_str());
      ImGui::Spacing();
   }
   std::string editDescription = std::format("Edit {}", GetEntitiesLabel(scene, context.selection.GetEntities()));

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
   UpdatePrefabOverrides(context, entity);
   // The bar is about one instance, and its buttons act on that one alone.
   if (!isEditingSeveral) {
      DrawPrefabBar(context, entity);
   }
   ImGui::Spacing();

   // A component removed from its section's menu is removed after the loop, so that nothing
   // is drawn from a component that no longer exists.
   const ComponentDescription* toRemove = nullptr;
   for (const ComponentDescription& description : context.components.GetComponents()) {
      if (description.type == typeid(Name) || description.type == typeid(PrefabInstance) || description.type == typeid(PrefabSource)) {
         continue;
      }
      void* component = description.tryGet(scene, entity);
      m_DrawnComparison = m_Comparison.FindShared(description);
      if (component == nullptr || (isEditingSeveral && m_DrawnComparison == nullptr)) {
         continue;
      }

      const ScopedId id(&description);
      // A component the instance has changed is marked as the asset browser marks a clip with
      // settings of its own. The ID stays the label's, so the section stays open or closed as the
      // mark comes and goes.
      m_OverriddenFields = FindOverriddenFields(description.name);
      const std::string header = m_OverriddenFields.empty() ? description.label : std::format("{} *###{}", description.label, description.label);
      const bool isOpen = Widgets::Section(header.c_str());
      if (!m_OverriddenFields.empty()) {
         ImGui::SetItemTooltip("%s", m_OverriddenFields.front().empty() ? (isEditingSeveral ? "Added in the active entity's prefab instance" : "Added in this prefab instance") : (isEditingSeveral ? "Changed in the active entity's prefab instance" : "Changed in this prefab instance"));
      }
      // Right-clicking the section's header opens its menu. Core components, which every
      // entity has, cannot be removed.
      const bool hasMenu = !description.isCore || !m_OverriddenFields.empty();
      if (hasMenu && ImGui::BeginPopupContextItem("ComponentMenu")) {
         if (!m_OverriddenFields.empty()) {
            if (ImGui::MenuItem(PKZL_ICON_ARROW_COUNTER_CLOCKWISE " Revert to Prefab")) {
               m_PendingRevert = PendingRevert{.entity = entity, .component = std::string(description.name)};
            }
            if (isEditingSeveral) {
               ImGui::SetItemTooltip("On every selected entity whose prefab instance changed it");
            }
            for (const std::string_view fieldName : m_OverriddenFields) {
               const FieldDescription* field = fieldName.empty() ? nullptr : description.FindField(fieldName);
               if (field != nullptr && ImGui::MenuItem(std::format(PKZL_ICON_ARROW_COUNTER_CLOCKWISE " Revert {}", field->label).c_str())) {
                  m_PendingRevert = PendingRevert{.entity = entity, .component = std::string(description.name), .field = std::string(fieldName)};
               }
            }
            if (!description.isCore) {
               ImGui::Separator();
            }
         }
         if (!description.isCore && ImGui::MenuItem(PKZL_ICON_TRASH " Remove Component")) {
            toRemove = &description;
         }
         ImGui::EndPopup();
      }
      if (isOpen) {
         // Compared with a copy made here, so that only what the widgets change is copied to the others.
         const std::any before = isEditingSeveral ? description.copy(scene, entity) : std::any();
         m_IsEditMadeToOthers = false;
         const EditResult edit = DrawComponent(description, component, context);
         if (edit && isEditingSeveral && !m_IsEditMadeToOthers) {
            m_MultiEdit.CopyChanges(scene, description, before, entity, BeginEditingOthers(context), m_RotationEditor.GetLastEdit());
         }
         isChanged |= static_cast<bool>(edit);
      }
      m_OverriddenFields.clear();
   }
   m_DrawnComparison = nullptr;
   if (toRemove != nullptr) {
      RemoveComponent(scene, *toRemove, BeginEditingOthers(context));
      toRemove->remove(scene, entity);
      editDescription = std::format("Remove {}", toRemove->label);
      isChanged = true;
   }

   if (!m_Comparison.unshared.empty()) {
      std::string names;
      for (const ComponentDescription* description : m_Comparison.unshared) {
         names += (names.empty() ? "" : ", ") + description->label;
      }
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::Spacing();
      ImGui::TextWrapped("On only some of the entities, and so not shown: %s", names.c_str());
   }

   ImGui::Spacing();
   if (const ComponentDescription* added = DrawAddComponent(context)) {
      editDescription = std::format("Add {}", added->label);
      isChanged = true;
   }
   if (isChanged && !ImGui::IsAnyItemActive()) {
      m_IsComparisonStale = true;
   }

   // A widget held down (a drag, a text field being typed in) is an edit still under way.
   m_EditRecorder.End(context, isChanged, ImGui::IsAnyItemActive(), editDescription);

   // Reverting is a step of its own, made once this frame's edit, if any, has been recorded.
   if (const std::optional<PendingRevert> revert = std::exchange(m_PendingRevert, std::nullopt); revert && scene.IsValid(revert->entity)) {
      if (revert->component.empty()) {
         RevertPrefabChanges(context, revert->entity);
      } else {
         std::vector<Entity> entities = m_Others;
         entities.push_back(revert->entity);
         RevertPrefabChange(context, entities, revert->component, revert->field);
         m_IsComparisonStale = true;
      }
   }
}


// Comparing every field of a few hundred entities takes a millisecond or so, too long to do every
// frame for marks that people glance at, so it is done a few times a second, and at once when the
// selection changes or an edit ends. Nothing but what is shown depends on it: edits look at the
// entities as they are.
void
PropertiesPanel::UpdateOthers(const EditorContext& context, const Entity active) {
   constexpr double comparisonInterval = 0.2;
   std::vector<Entity> others;
   for (const Entity entity : context.selection.GetEntities()) {
      if (entity != active && context.scene.IsValid(entity)) {
         others.push_back(entity);
      }
   }
   if (active != m_ComparedActive || others != m_Others) {
      m_ComparedActive = active;
      m_Others = std::move(others);
      m_MultiEdit.Clear();
      m_IsComparisonStale = true;
   }
   if (m_Others.empty()) {
      m_Comparison = {};
      return;
   }
   if (const double time = ImGui::GetTime(); m_IsComparisonStale || time >= m_ComparedAt + comparisonInterval) {
      m_Comparison = CompareEntities(context.scene, context.components, active, m_Others);
      m_ComparedAt = time;
      m_IsComparisonStale = false;
   }
}


std::span<const Entity>
PropertiesPanel::BeginEditingOthers(const EditorContext& context) {
   m_EditRecorder.Include(context.scene, context.components, m_Others);
   m_IsEditMadeToOthers = true;
   return m_Others;
}


void
PropertiesPanel::MarkRow(const std::string_view field, const std::string_view part) const {
   const FieldComparison* comparison = m_DrawnComparison != nullptr ? m_DrawnComparison->FindField(field) : nullptr;
   const bool isDiffering = comparison != nullptr && (part.empty() ? comparison->isDiffering : comparison->IsPartDiffering(part));
   Widgets::SetNextRowMark(isDiffering ? "Differs between the selected entities. This is the active one's." : "");
}


void
PropertiesPanel::DrawUnsharedNote(const std::string_view field) const {
   const FieldComparison* comparison = m_DrawnComparison != nullptr ? m_DrawnComparison->FindField(field) : nullptr;
   if (comparison == nullptr || comparison->unsharedCount == 0) {
      return;
   }
   const char* reason = "";
   switch (comparison->unsharedReason) {
      case UnsharedReason::Skeleton:
         reason = "have another skeleton";
         break;
      case UnsharedReason::Graph:
         reason = "play another graph";
         break;
      case UnsharedReason::ScriptClass:
         reason = "have another script class";
         break;
      case UnsharedReason::List:
         reason = "have another list";
         break;
      case UnsharedReason::None:
         break;
   }
   const ScopedColor color(ImGuiCol_Text, Theme::Warning);
   ImGui::TextWrapped("Not changed on %zu of the other entities, which %s.", comparison->unsharedCount, reason);
}


// Found against the version of the prefab the instance was last updated from, which the editor's
// PrefabLibrary holds. While a widget is held, the overrides found before it was are kept: the
// edit is not finished, and the mark should not flicker as a value is dragged past the prefab's.
void
PropertiesPanel::UpdatePrefabOverrides(EditorContext& context, const Entity entity) {
   const Entity root = FindPrefabInstanceRoot(context.scene, entity);
   if (root != m_InstanceRoot || !ImGui::IsAnyItemActive()) {
      m_InstanceRoot = root;
      m_PrefabOverrides = {};
      const Scene* prefab = root.IsNull() ? nullptr : context.prefabs.Find(context.scene.Get<const PrefabInstance>(root).Prefab);
      if (prefab != nullptr) {
         try {
            m_PrefabOverrides = FindPrefabOverrides(context.scene, context.components, root, *prefab);
         } catch (const std::exception&) {
            // An instance that cannot be compared (see BuildExpected) shows no overrides.
         }
      }
   }
   const PrefabSource* source = context.scene.TryGet<PrefabSource>(entity);
   m_PrefabSource = source != nullptr && !root.IsNull() ? source->Entity : Id{};
}


std::vector<std::string_view>
PropertiesPanel::FindOverriddenFields(const std::string_view component) const {
   std::vector<std::string_view> fields;
   if (m_PrefabSource.Value == 0) {
      return fields;
   }
   for (const PrefabOverride& entry : m_PrefabOverrides.Overrides) {
      if (entry.Entity == m_PrefabSource && entry.Component == component) {
         fields.push_back(entry.Field);
      }
   }
   return fields;
}


// Under the entity's name: which prefab the entity's instance is of, and what can be done with
// the instance as a whole. Applying writes the prefab's file, and opening replaces the scene being
// edited, so both are left to the editor (PrefabRequest); reverting is an edit to the scene.
void
PropertiesPanel::DrawPrefabBar(EditorContext& context, const Entity entity) {
   if (m_InstanceRoot.IsNull()) {
      return;
   }
   const AssetId prefabId = context.scene.Get<const PrefabInstance>(m_InstanceRoot).Prefab;
   const AssetInfo* asset = context.assetDatabase.FindAsset(prefabId);
   const bool isAvailable = context.prefabs.Contains(prefabId);
   ImGui::Spacing();
   {
      const ScopedColor color(ImGuiCol_Text, isAvailable ? Theme::BrandIndigoLight : Theme::Warning);
      const std::string name = asset != nullptr ? asset->name : std::format("{}", prefabId);
      if (!isAvailable) {
         ImGui::TextWrapped(PKZL_ICON_WARNING " Prefab %s is missing or broken: the instance is kept as it was.", name.c_str());
      } else if (m_PrefabSource.Value == 0 && entity != m_InstanceRoot) {
         ImGui::TextWrapped(PKZL_ICON_CUBE " Added to an instance of %s", name.c_str());
      } else {
         ImGui::TextWrapped(PKZL_ICON_CUBE " Instance of %s", name.c_str());
      }
   }
   if (entity != m_InstanceRoot) {
      if (ImGui::SmallButton("Select Instance")) {
         context.selection.Set(m_InstanceRoot);
      }
      ImGui::SameLine();
   }
   if (ImGui::SmallButton("Open")) {
      context.prefabRequest = {.kind = PrefabRequest::Kind::Open, .entity = m_InstanceRoot};
   }
   ImGui::SetItemTooltip("Opens the prefab in the prefab editor, beside the scene");
   if (isAvailable) {
      ImGui::SameLine();
      if (ImGui::SmallButton("Apply")) {
         context.prefabRequest = {.kind = PrefabRequest::Kind::Apply, .entity = m_InstanceRoot};
      }
      ImGui::SetItemTooltip("Makes this instance, with its changes and added entities, the prefab, which every instance then follows");
      ImGui::SameLine();
      if (ImGui::SmallButton("Revert")) {
         m_PendingRevert = PendingRevert{.entity = m_InstanceRoot};
      }
      ImGui::SetItemTooltip("Undoes every change made to this instance, and removes the entities added to it");
   }

   // Components the instance removed have no section to mark, so they are listed here.
   if (m_PrefabSource.Value != 0) {
      for (const PrefabComponentRemoval& removal : m_PrefabOverrides.RemovedComponents) {
         if (removal.Entity != m_PrefabSource) {
            continue;
         }
         const ScopedId id(removal.Component.c_str());
         {
            const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
            ImGui::Text("Removed %s", removal.Component.c_str());
         }
         ImGui::SameLine();
         if (ImGui::SmallButton("Restore")) {
            m_PendingRevert = PendingRevert{.entity = entity, .component = removal.Component};
         }
      }
   }
}


// Over a Camera's fields: a warning when the scene's cameras leave it unclear which one the scene
// starts with (see FindPrimaryCamera).
void
PropertiesPanel::DrawPrimaryCameraWarning(const Scene& scene) {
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


// Over an AudioEmitter's fields: a warning when it is spatial and the scene has nothing to hear it
// from, so that it would be heard from the origin (see AudioSystem::FindListener).
void
PropertiesPanel::DrawAudioListenerWarning(const Scene& scene, const AudioEmitter& emitter) {
   if (!emitter.IsSpatial) {
      return;
   }
   bool hasListener = false;
   scene.Each<const AudioListener>([&](Entity, const AudioListener&) {
      hasListener = true;
   });
   if (!hasListener) {
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextWrapped("The scene has no Audio Listener, so this emitter will be heard from the scene's origin. Add one to the camera's entity.");
   }
}


// Chooses how to draw a component: a hand-written section for components that need one, and
// one generated from its fields for everything else.
EditResult
PropertiesPanel::DrawComponent(const ComponentDescription& description, void* component, const EditorContext& context) {
   if (description.type == typeid(Transform)) {
      return DrawTransform(*static_cast<Transform*>(component));
   }
   if (description.type == typeid(Light)) {
      return DrawLight(*static_cast<Light*>(component));
   }
   if (description.type == typeid(SkyLight)) {
      return DrawSkyLight(*static_cast<SkyLight*>(component), context);
   }
   if (description.type == typeid(Socket)) {
      return DrawSocket(*static_cast<Socket*>(component), context);
   }
   if (description.type == typeid(MeshInstance)) {
      return DrawMeshInstance(*static_cast<MeshInstance*>(component), context);
   }
   if (description.type == typeid(AudioEmitter)) {
      DrawAudioListenerWarning(context.scene, *static_cast<const AudioEmitter*>(component));
      return DrawFields(description, component, context);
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
   if (description.type == typeid(Ragdoll)) {
      return DrawRagdoll(description, *static_cast<Ragdoll*>(component), context);
   }
   if (description.type == typeid(Script)) {
      return DrawScript(*static_cast<Script*>(component), context);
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
EditResult
DrawCollisionLayer(const char* label, uint32_t& layer, const CollisionLayers& layers) {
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
EditResult
DrawScriptClass(const char* label, std::string& className, const std::vector<std::string>& classes) {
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


// Rows of values that each override a default, as a graph's inputs on an Animator and a script's
// fields on a Script do, drawn the same way for both: the value, muted while it is the default,
// and a button at the right of the cell, Reset for a value that is set, or Remove for one that
// nothing uses any more. BeginRow starts a row and sizes the value to leave room for the button,
// wherever the value ends; DrawButton then draws the button, a single click, and so a whole edit
// at once.
class OverrideRows {
public:
   OverrideRows()
   : m_ButtonWidth(ImGui::CalcTextSize("Remove").x + ImGui::GetStyle().FramePadding.x * 2.0f) {}

   // tooltip, if any, is shown on hovering over the label.
   void BeginRow(const char* label, const char* tooltip = nullptr) {
      Widgets::SetNextRowTooltip(tooltip != nullptr ? tooltip : "");
      Widgets::Row(label);
      m_ButtonX = ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - m_ButtonWidth;
      ImGui::SetNextItemWidth(-(m_ButtonWidth + ImGui::GetStyle().ItemInnerSpacing.x));
   }

   bool DrawButton(const char* label, const bool isEnabled) const {
      ImGui::SameLine();
      ImGui::SetCursorPosX(m_ButtonX);
      ImGui::BeginDisabled(!isEnabled);
      const bool isClicked = ImGui::Button(label, {m_ButtonWidth, 0.0f});
      ImGui::EndDisabled();
      return isClicked;
   }

private:
   float m_ButtonWidth = 0.0f;
   float m_ButtonX = 0.0f;
};


// How many elements a script's list field has, for its row and its Reset button's tooltip.
std::string
DescribeScriptListSize(const std::size_t count) {
   return count == 0 ? std::string("empty") : std::format("{} {}", count, count == 1 ? "element" : "elements");
}


// A script field's default, for the tooltip of its Reset button. Empty for vectors and rotations,
// which are too long to read in one.
std::string
DescribeScriptFieldDefault(const ScriptFieldValue& value) {
   if (value.isList) {
      return DescribeScriptListSize(value.items.size());
   }
   switch (value.type) {
      case ScriptFieldType::Bool:
         return std::get<bool>(value.value) ? "on" : "off";
      case ScriptFieldType::Int:
      case ScriptFieldType::Long:
         return std::format("{}", std::get<int64_t>(value.value));
      case ScriptFieldType::Uint:
      case ScriptFieldType::Ulong:
         return std::format("{}", std::get<uint64_t>(value.value));
      case ScriptFieldType::Float:
      case ScriptFieldType::Double:
         return std::format("{:g}", std::get<double>(value.value));
      case ScriptFieldType::String:
         return std::format("\"{}\"", std::get<std::string>(value.value));
      case ScriptFieldType::Enum:
         return std::get<std::string>(value.value);
      case ScriptFieldType::Vector2:
      case ScriptFieldType::Vector3:
      case ScriptFieldType::Vector4:
      case ScriptFieldType::Quaternion:
         return {};
      case ScriptFieldType::Prefab:
      case ScriptFieldType::Font:
      case ScriptFieldType::Texture:
      case ScriptFieldType::Scene:
      case ScriptFieldType::AudioClip:
      case ScriptFieldType::Material:
         return "none";
      default:
         // The defaults of entities and views of them are always none: a class cannot know the
         // scene's entities.
         return "none";
   }
}


// Why a saved value no longer applies to its script (see ScriptFieldDescription::Accepts).
std::string
DescribeStaleScriptField(const ScriptFieldEntry& entry, const std::string& className, const ScriptClassDescription* description) {
   if (description == nullptr) {
      return std::format("The scripts have no class {}, so this value is not used. It is kept until the class is back, or it is removed.", className);
   }
   const ScriptFieldDescription* field = description->FindField(entry.name);
   if (field == nullptr) {
      return std::format("{} has no exposed field {}: it was renamed or removed, or is no longer public or [SerializeField]. The value is not used.", className, entry.name);
   }
   if (!entry.value) {
      return std::format("The value cannot be read as a {}, so it is not used.", entry.tag.empty() ? std::string("value") : entry.tag);
   }
   if (entry.value->type != field->type || entry.value->isList != field->isList) {
      return std::format("{} is now a {}, not a {}, so this value is not used.", entry.name, MakeScriptFieldTag(field->type, field->isList), entry.tag);
   }
   if (field->isList) {
      return std::format("The enum of {} has no value named one of {} any more, so this value is not used.", entry.name, entry.text);
   }
   return std::format("The enum of {} has no value named {} any more, so this value is not used.", entry.name, entry.text);
}

}


EditResult
PropertiesPanel::DrawFields(const ComponentDescription& description, void* component, const EditorContext& context) {
   EditResult result;
   const PropertyTable table(description.label.c_str());
   if (!table) {
      return result;
   }
   for (const FieldDescription& field : description.fields) {
      if (!IsHiddenReading(field, context)) {
         result |= DrawFieldRow(field, component, context);
      }
   }
   return result;
}


EditResult
PropertiesPanel::DrawFieldRow(const FieldDescription& field, void* component, const EditorContext& context) {
   EditResult result;
   // For the rows drawn here rather than by DrawField, which sets it itself. Not a list's: its
   // first row is its first element's.
   Widgets::SetNextRowTooltip(field.type == FieldType::List ? std::string_view() : field.settings.tooltip);
   if (field.type != FieldType::List) {
      MarkRow(field.name);
   }
   if (field.type == FieldType::Id && field.settings.hint == FieldHint::Entity && field.settings.isEditable) {
      const ScopedId id(field.label.c_str());
      Widgets::Row(field.label.c_str());
      const bool isChanged = ChooseEntity(field.Get<Id>(component), context.scene);
      return EditResult{.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
   }
   if (field.type == FieldType::Uint32 && field.settings.hint == FieldHint::CollisionLayer && field.settings.isEditable) {
      return DrawCollisionLayer(field.label.c_str(), field.Get<uint32_t>(component), context.collisionLayers);
   }
   if (field.type == FieldType::String && field.settings.hint == FieldHint::ScriptClass && field.settings.isEditable) {
      return DrawScriptClassRow(field.label.c_str(), field.Get<std::string>(component), context);
   }
   if (field.type == FieldType::List && field.settings.isEditable) {
      result |= DrawListField(field, component, context);
   } else {
      result |= DrawFieldOrJoint(field, component, context);
   }
   // A field the prefab instance overrides is tinted with the accent (its last row, for a list).
   if (std::ranges::contains(m_OverriddenFields, field.name)) {
      ImVec4 tint = Theme::Accent;
      tint.w = 0.25f;
      ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg1, ImGui::GetColorU32(tint));
   }
   if (const FieldComparison* comparison = m_DrawnComparison != nullptr ? m_DrawnComparison->FindField(field.name) : nullptr; comparison != nullptr && comparison->unsharedCount > 0) {
      Widgets::Row("");
      DrawUnsharedNote(field.name);
   }
   return result;
}


// A Ragdoll's fields, in groups, without those that do nothing in its mode. With several entities
// selected, the mode is the active one's.
EditResult
PropertiesPanel::DrawRagdoll(const ComponentDescription& description, Ragdoll& ragdoll, const EditorContext& context) {
   EditResult result;
   const auto drawGroup = [&](const char* heading, const std::initializer_list<std::string_view> fields) {
      ImGui::SeparatorText(heading);
      if (const PropertyTable table(heading); table) {
         for (const std::string_view name : fields) {
            // Tools and scripts find the fields by the same names (see RegisterPhysicsComponents).
            const FieldDescription* const field = description.FindField(name);
            PKZL_CORE_ASSERT(field != nullptr, "The Ragdoll has no field '{}'", name);
            result |= DrawFieldRow(*field, &ragdoll, context);
         }
      }
   };
   // The fields of a fall the engine starts, from either of the modes it can start one in. Muscles
   // that start with no strength have nothing to fade.
   const auto drawKnockdown = [&](const std::initializer_list<std::string_view> fields) {
      drawGroup("When Knocked Down", fields);
      if (ragdoll.KnockdownStrength > 0.0f) {
         if (const PropertyTable table("KnockdownFade"); table) {
            result |= DrawFieldRow(*description.FindField("fadeTime"), &ragdoll, context);
         }
      }
   };

   if (const PropertyTable table("Ragdoll"); table) {
      result |= DrawFieldRow(*description.FindField("asset"), &ragdoll, context);
      result |= DrawFieldRow(*description.FindField("mode"), &ragdoll, context);
   }
   switch (ragdoll.Mode) {
      case RagdollMode::Animated:
         drawGroup("Animated", {"isKinematicWhenAnimated"});
         drawKnockdown({"knockdownStrength"});
         break;
      case RagdollMode::Powered:
         drawGroup("Powered", {"poweredMask", "strength", "hitStrength", "recoveryTime"});
         drawKnockdown({"knockdownDistance", "knockdownStrength"});
         break;
      case RagdollMode::Falling:
         if (ragdoll.IsKnockedDown) {
            drawGroup("Falling", {"knockdownStrength", "fadeTime", "followOffset"});
         } else {
            drawGroup("Falling", {"strength", "fadeTime", "followOffset"});
         }
         break;
   }
   drawGroup("All Modes", {"blendInTime", "blendOutTime", "layer"});
   if (context.isPlaying) {
      switch (ragdoll.Mode) {
         case RagdollMode::Animated:
            drawGroup("Now", {"weight"});
            break;
         case RagdollMode::Powered:
            drawGroup("Now", {"weight", "recovery", "deviation"});
            break;
         case RagdollMode::Falling:
            drawGroup("Now", {"weight", "tone", "isKnockedDown"});
            break;
      }
   }
   const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
   ImGui::TextWrapped("Settings that only other modes use are hidden.");
   return result;
}


EditResult
PropertiesPanel::DrawFieldOrJoint(const FieldDescription& field, void* object, const EditorContext& context) {
   if (field.type != FieldType::String || field.settings.hint != FieldHint::Joint || !field.settings.isEditable) {
      return DrawField(field, object, m_RotationEditor, &context.assetDatabase);
   }
   const Entity skeletonEntity = FindAnimatedSkeleton(context.scene, context.selection.GetActive());
   const SkeletonAsset* skeleton = skeletonEntity.IsNull() ? nullptr : m_Animation.FindSkeleton(context.scene.Get<SkeletonPose>(skeletonEntity).Skeleton);
   const AssetId skeletonId = skeleton == nullptr ? AssetId{} : context.scene.Get<SkeletonPose>(skeletonEntity).Skeleton;
   if (skeletonId != m_FieldJointsSkeleton) {
      m_FieldJointsSkeleton = skeletonId;
      m_FieldJoints = skeleton == nullptr ? std::vector<JointListEntry>{} : MakeJointList(skeleton->skeleton);
   }
   if (skeleton == nullptr) {
      return DrawField(field, object, m_RotationEditor, &context.assetDatabase);
   }
   std::string& joint = field.Get<std::string>(object);
   const ScopedId id(field.label.c_str());
   Widgets::SetNextRowTooltip(field.settings.tooltip);
   Widgets::Row(field.label.c_str());
   return JointCombo(joint, m_FieldJoints, m_JointSearch, std::format("The skeleton has no joint named '{}'", joint));
}


// Elements are numbered from 1 for people. Adding or removing one is a whole edit in one frame.
EditResult
PropertiesPanel::DrawListField(const FieldDescription& field, void* component, const EditorContext& context) {
   EditResult result;
   const ScopedId listId(field.label.c_str());
   std::optional<std::size_t> removal;
   for (std::size_t i = 0; i < field.GetListSize(component); ++i) {
      const ScopedId elementId(static_cast<int>(i));
      void* element = field.GetListElement(component, i);
      for (const FieldDescription& elementField : field.elementFields) {
         if (IsHiddenReading(elementField, context)) {
            continue;
         }
         FieldDescription labelled = elementField;
         labelled.label = std::format("{} {}: {}", field.label, i + 1, elementField.label);
         result |= DrawFieldOrJoint(labelled, element, context);
      }
      Widgets::Row("");
      if (ImGui::SmallButton(std::format(PKZL_ICON_TRASH " Remove {} {}", field.label, i + 1).c_str())) {
         removal = i;
      }
   }
   MarkRow(field.name);
   Widgets::Row(field.label.c_str());
   if (ImGui::SmallButton(PKZL_ICON_PLUS " Add")) {
      field.ResizeList(component, field.GetListSize(component) + 1);
      result |= EditResult{.isChanged = true, .isStarted = true, .isFinished = true};
   }
   if (removal) {
      field.EraseListElement(component, *removal);
      result |= EditResult{.isChanged = true, .isStarted = true, .isFinished = true};
   }
   return result;
}


// A script class, chosen from the built scripts' classes, and Edit Script to open its source.
EditResult
PropertiesPanel::DrawScriptClassRow(const char* label, std::string& className, const EditorContext& context) {
   const EditResult result = DrawScriptClass(label, className, context.scriptClasses);
   const ScopedId id("EditScript");
   Widgets::Row("");
   const ScopedDisabled disabled(className.empty());
   if (ImGui::Button(PKZL_ICON_CODE " Edit Script")) {
      m_OnEditScript(className);
   }
   ImGui::SetItemTooltip("Open the class's source in the code editor (Scripts > Code Editor)");
   return result;
}


// A Script's class, then, under a heading of their own, a row for each field the class exposes,
// and any saved values the class no longer takes (see "Script fields" in docs/Scripting.md). The
// fields are laid out as a graph's inputs are on an Animator (see DrawGraphInputs and
// OverrideRows), since both are values that override defaults set elsewhere.
//
// The component keeps only the values that differ from the class's defaults. A field it has no
// value for shows its default, muted, and editing it adds one; Reset removes it again. While the
// game plays, each row shows the instance's live value instead, read once a frame for the
// selected entity, and an edit is also set on the instance at once. The component is changed as
// it would be in edit mode, and so is undone, and put back when play stops, like any other edit
// made while playing.
//
// A value the class no longer takes (its field was renamed, removed or retyped, or the class
// itself is missing) is listed after the fields, with what changed in its tooltip, and kept until
// it is removed here: nothing is dropped just because the scripts changed.
EditResult
PropertiesPanel::DrawScript(Script& script, const EditorContext& context) {
   EditResult result;
   {
      const PropertyTable table("Script");
      if (!table) {
         return result;
      }
      MarkRow("className");
      result |= DrawScriptClassRow("Class", script.ClassName, context);
   }

   // Fields is always a JSON object, or empty: scene loading refuses anything else, and the editor
   // writes it only through SetScriptField and RemoveScriptField.
   const std::vector<ScriptFieldEntry> saved = ReadScriptFields(script.Fields).value_or(std::vector<ScriptFieldEntry>{});
   const auto found = std::ranges::find(context.scriptClassDescriptions, script.ClassName, &ScriptClassDescription::name);
   const ScriptClassDescription* description = found != context.scriptClassDescriptions.end() ? &*found : nullptr;
   const bool hasFields = description != nullptr && !description->fields.empty();
   if (!hasFields && saved.empty()) {
      return result;
   }
   // A heading of their own, as for a graph's inputs: the fields are named by the script, and one
   // called "Class" must not be mistaken for the component's own.
   ImGui::SeparatorText("Script Fields");
   DrawUnsharedNote("fields");
   const PropertyTable table("ScriptFields");
   if (!table) {
      return result;
   }
   OverrideRows rows;

   std::vector<ScriptFieldEntry> live;
   const bool isLive = context.isPlaying && context.scriptSystem != nullptr;
   if (isLive) {
      if (const std::optional<std::string> values = context.scriptSystem->GetScriptFields(context.selection.GetActive())) {
         live = ReadScriptFields(*values).value_or(std::vector<ScriptFieldEntry>{});
      }
   }
   const auto findEntry = [](const std::vector<ScriptFieldEntry>& entries, const std::string& name) -> const ScriptFieldEntry* {
      const auto entry = std::ranges::find(entries, name, &ScriptFieldEntry::name);
      return entry != entries.end() ? &*entry : nullptr;
   };

   if (description != nullptr) {
      for (const ScriptFieldDescription& field : description->fields) {
         const ScriptFieldEntry* entry = findEntry(saved, field.name);
         const bool isSet = entry != nullptr && field.Accepts(*entry);
         ScriptFieldValue value = isSet ? *entry->value : field.defaultValue;
         if (const ScriptFieldEntry* liveEntry = findEntry(live, field.name); liveEntry != nullptr && liveEntry->value && liveEntry->value->type == field.type && liveEntry->value->isList == field.isList) {
            value = *liveEntry->value;
         }
         const ScriptFieldValue shown = value;

         const ScopedId id(field.name.c_str());
         MarkRow("fields", field.name);
         rows.BeginRow(field.label.c_str(), field.tooltip.c_str());
         EditResult edit;
         if (field.isList) {
            // The list's own row says how long it is, and holds its Reset; a row for each
            // element follows.
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(DescribeScriptListSize(value.items.size()).c_str());
            if (m_DrawnComparison != nullptr) {
               ImGui::SetItemTooltip("A change to a list is made only to the selected entities whose list is the same.");
            }
         } else {
            // std::optional<ScopedColor> muted;
            // if (!isSet) {
            //    muted.emplace(ImGuiCol_Text, Theme::TextMuted);
            // }
            edit = DrawScriptFieldValue(field, value.value, field.name, context);
         }
         const bool isReset = rows.DrawButton("Reset", isSet);
         const std::string defaultText = DescribeScriptFieldDefault(field.defaultValue);
         if (defaultText.empty()) {
            ImGui::SetItemTooltip("Use the class's default again.");
         } else {
            ImGui::SetItemTooltip("Use the class's default (%s) again.", defaultText.c_str());
         }
         if (field.isList && !isReset) {
            // A row per element, numbered from 1 for people, each with Remove, then Add. The
            // whole list is the field's value, so any change to it writes all of it.
            std::optional<std::size_t> removal;
            for (std::size_t i = 0; i < value.items.size(); ++i) {
               const ScopedId elementId(static_cast<int>(i));
               rows.BeginRow(std::format("   {}", i + 1).c_str());
               edit |= DrawScriptFieldValue(field, value.items[i], std::format("{}/{}", field.name, i), context);
               if (rows.DrawButton("Remove", true)) {
                  removal = i;
               }
            }
            Widgets::Row("");
            if (ImGui::SmallButton(PKZL_ICON_PLUS " Add")) {
               value.items.push_back(MakeDefaultScriptFieldValue(field.type).value);
               edit |= Widgets::GetInstantResult(true);
            }
            if (removal) {
               value.items.erase(value.items.begin() + static_cast<std::ptrdiff_t>(*removal));
               edit |= Widgets::GetInstantResult(true);
            }
         }

         if (isReset) {
            script.Fields = RemoveScriptField(script.Fields, field.name);
            if (isLive) {
               context.scriptSystem->SetScriptField(context.selection.GetActive(), field.name, field.defaultValue);
            }
            RemoveScriptFieldValue(context, BeginEditingOthers(context), script.ClassName, field.name, &field);
            result |= Widgets::GetInstantResult(true);
         } else if (edit) {
            script.Fields = SetScriptField(script.Fields, field.name, value);
            if (isLive) {
               context.scriptSystem->SetScriptField(context.selection.GetActive(), field.name, value);
            }
            m_MultiEdit.CopyScriptField(context, BeginEditingOthers(context), script.ClassName, field, shown, value, m_RotationEditor.GetLastEdit());
            result |= edit;
         }
      }
   }

   // Saved values the class does not take, shown as saved, with a button each to remove them.
   for (const ScriptFieldEntry& entry : saved) {
      const ScriptFieldDescription* field = description != nullptr ? description->FindField(entry.name) : nullptr;
      if (field != nullptr && field->Accepts(entry)) {
         continue;
      }
      const ScopedId id(entry.name.c_str());
      const std::string reason = DescribeStaleScriptField(entry, script.ClassName, description);
      MarkRow("fields", entry.name);
      rows.BeginRow(entry.name.c_str(), reason.c_str());
      {
         const ScopedColor muted(ImGuiCol_Text, Theme::TextMuted);
         std::string text = std::format("{} {}", entry.tag, entry.text);
         ImGui::InputText("##Value", &text, ImGuiInputTextFlags_ReadOnly);
      }
      const bool isRemoved = rows.DrawButton("Remove", true);
      ImGui::SetItemTooltip("%s", reason.c_str());
      if (isRemoved) {
         script.Fields = RemoveScriptField(script.Fields, entry.name);
         RemoveScriptFieldValue(context, BeginEditingOthers(context), script.ClassName, entry.name, nullptr);
         result |= Widgets::GetInstantResult(true);
      }
   }
   return result;
}


// The value column of a script field's row (see DrawScript), with the widget its type
// takes: the same ones as component fields, for numbers, vectors, rotations (as Euler angles),
// choices of enum values, prefabs, chosen from the project's, and entities, chosen by name, and
// for a physics view, only from those with the component it needs.
EditResult
PropertiesPanel::DrawScriptFieldValue(const ScriptFieldDescription& field, ScriptValue& value, const std::string_view rotationKey, const EditorContext& context) {
   const bool hasRange = field.min < field.max;
   const ImGuiSliderFlags clamp = hasRange ? ImGuiSliderFlags_AlwaysClamp : ImGuiSliderFlags_None;
   const float speed = hasRange ? (field.max - field.min) / 200.0f : 0.01f;
   // The value's format, with the field's unit after it, as a graph input's or a component field's.
   const auto format = [&](const char* number) {
      return MakeNumberFormat(number, field.units);
   };
   switch (field.type) {
      case ScriptFieldType::Bool: {
         bool flag = std::get<bool>(value);
         const bool isChanged = ImGui::Checkbox("##Value", &flag);
         value = flag;
         return Widgets::GetInstantResult(isChanged);
      }
      case ScriptFieldType::Int: {
         int32_t number = static_cast<int32_t>(std::get<int64_t>(value));
         const int32_t min = static_cast<int32_t>(std::ceil(field.min));
         const int32_t max = static_cast<int32_t>(std::floor(field.max));
         const bool isChanged = ImGui::DragScalar("##Value", ImGuiDataType_S32, &number, std::max(speed, 0.1f), hasRange ? &min : nullptr, hasRange ? &max : nullptr, format("%d").c_str(), clamp);
         value = int64_t{number};
         return Widgets::GetItemResult(isChanged);
      }
      case ScriptFieldType::Long: {
         int64_t number = std::get<int64_t>(value);
         const int64_t min = static_cast<int64_t>(std::ceil(field.min));
         const int64_t max = static_cast<int64_t>(std::floor(field.max));
         const bool isChanged = ImGui::DragScalar("##Value", ImGuiDataType_S64, &number, std::max(speed, 0.1f), hasRange ? &min : nullptr, hasRange ? &max : nullptr, format("%lld").c_str(), clamp);
         value = number;
         return Widgets::GetItemResult(isChanged);
      }
      case ScriptFieldType::Uint: {
         uint32_t number = static_cast<uint32_t>(std::get<uint64_t>(value));
         const uint32_t min = static_cast<uint32_t>(std::max(0.0f, std::ceil(field.min)));
         const uint32_t max = static_cast<uint32_t>(std::max(0.0f, std::floor(field.max)));
         const bool isChanged = ImGui::DragScalar("##Value", ImGuiDataType_U32, &number, std::max(speed, 0.1f), hasRange ? &min : nullptr, hasRange ? &max : nullptr, format("%u").c_str(), clamp);
         value = uint64_t{number};
         return Widgets::GetItemResult(isChanged);
      }
      case ScriptFieldType::Ulong: {
         uint64_t number = std::get<uint64_t>(value);
         const uint64_t min = static_cast<uint64_t>(std::max(0.0f, std::ceil(field.min)));
         const uint64_t max = static_cast<uint64_t>(std::max(0.0f, std::floor(field.max)));
         const bool isChanged = ImGui::DragScalar("##Value", ImGuiDataType_U64, &number, std::max(speed, 0.1f), hasRange ? &min : nullptr, hasRange ? &max : nullptr, format("%llu").c_str(), clamp);
         value = number;
         return Widgets::GetItemResult(isChanged);
      }
      case ScriptFieldType::Float: {
         float number = static_cast<float>(std::get<double>(value));
         const std::string numberFormat = format("%.3f");
         const EditResult edit = Widgets::FloatValue("##Value", number, {.speed = speed, .min = field.min, .max = field.max, .format = numberFormat.c_str()});
         value = static_cast<double>(number);
         return edit;
      }
      case ScriptFieldType::Double: {
         double number = std::get<double>(value);
         const double min = field.min;
         const double max = field.max;
         const bool isChanged = ImGui::DragScalar("##Value", ImGuiDataType_Double, &number, speed, hasRange ? &min : nullptr, hasRange ? &max : nullptr, format("%.6g").c_str(), clamp);
         value = number;
         return Widgets::GetItemResult(isChanged);
      }
      case ScriptFieldType::String: {
         std::string text = std::get<std::string>(value);
         const EditResult edit = Widgets::TextValue("##Value", text);
         value = std::move(text);
         return edit;
      }
      case ScriptFieldType::Enum: {
         std::string& name = std::get<std::string>(value);
         bool isChanged = false;
         if (ImGui::BeginCombo("##Value", name.c_str())) {
            for (const std::string& enumName : field.enumValues) {
               if (ImGui::Selectable(enumName.c_str(), enumName == name)) {
                  name = enumName;
                  isChanged = true;
               }
            }
            ImGui::EndCombo();
         }
         return Widgets::GetInstantResult(isChanged);
      }
      case ScriptFieldType::Vector2:
      case ScriptFieldType::Vector4: {
         // One field per component, sharing the width, as Vec3Value draws a Vector3, so that
         // only the component being dragged is outlined rather than the whole group.
         std::array<float, 4>& components = std::get<std::array<float, 4>>(value);
         const std::string vectorFormat = format("%.3f");
         const int count = field.type == ScriptFieldType::Vector2 ? 2 : 4;
         const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
         const float componentWidth = (ImGui::CalcItemWidth() - static_cast<float>(count - 1) * spacing) / static_cast<float>(count);
         EditResult edit;
         for (int i = 0; i < count; ++i) {
            const ScopedId componentId(i);
            if (i > 0) {
               ImGui::SameLine(0.0f, spacing);
            }
            ImGui::SetNextItemWidth(componentWidth);
            edit |= Widgets::FloatValue("##Value", components[i], {.speed = speed, .format = vectorFormat.c_str()});
         }
         return edit;
      }
      case ScriptFieldType::Vector3: {
         std::array<float, 4>& components = std::get<std::array<float, 4>>(value);
         std::array<float, 3> vector = {components[0], components[1], components[2]};
         const std::string vectorFormat = format("%.3f");
         const EditResult edit = Widgets::Vec3Value(vector, 0.0f, {.format = vectorFormat.c_str()});
         components = {vector[0], vector[1], vector[2], 0.0f};
         return edit;
      }
      case ScriptFieldType::Quaternion: {
         std::array<float, 4>& components = std::get<std::array<float, 4>>(value);
         auto rotation = m_ScriptRotations.find(rotationKey);
         if (rotation == m_ScriptRotations.end()) {
            rotation = m_ScriptRotations.emplace(std::string(rotationKey), rtm::quat_identity()).first;
         }
         rotation->second = rtm::quat_load(components.data());
         const EditResult edit = m_RotationEditor.EditValue(rotation->second);
         rtm::quat_store(rotation->second, components.data());
         return edit;
      }
      case ScriptFieldType::Prefab:
      case ScriptFieldType::Font:
      case ScriptFieldType::Texture:
      case ScriptFieldType::Scene:
      case ScriptFieldType::AudioClip:
      case ScriptFieldType::Material:
         return AssetComboValue(std::get<Guid>(value), GetAssetTypeName(GetScriptAssetFieldType(field.type)), context.assetDatabase);
      default: {
         // An Entity, or a view of one, chosen from the scene's entities.
         Id& id = std::get<Id>(value);
         const std::string_view component = GetScriptViewComponent(field.type);
         const ComponentDescription* required = component.empty() ? nullptr : context.components.Find(component);
         const bool isChanged = ChooseEntity(id, context.scene, required);
         if (required != nullptr) {
            ImGui::SetItemTooltip("Entities with a %s", required->label.c_str());
         }
         return Widgets::GetInstantResult(isChanged);
      }
   }
}


// A Collider's fields, refitted around the entity's meshes when its shape changes, as a new
// Collider is (see DrawAddComponent): a box's half extents say nothing about the radius of a
// capsule around the same model. Fit to Meshes refits it on request, after the model's pose or
// the collider's fields have changed. With several entities selected, each one's collider is fitted to
// its own meshes.
EditResult
PropertiesPanel::DrawCollider(const ComponentDescription& description, Collider& collider, const EditorContext& context) {
   const Entity entity = context.selection.GetActive();
   const ColliderShape shape = collider.Shape;
   EditResult result = DrawFields(description, &collider, context);
   if (collider.Shape != shape) {
      FitColliderToMeshes(context, entity, collider);
      for (const Entity other : BeginEditingOthers(context)) {
         if (Collider* otherCollider = context.scene.TryGet<Collider>(other)) {
            otherCollider->Shape = collider.Shape;
            FitColliderToMeshes(context, other, *otherCollider);
         }
      }
   }
   if (ImGui::Button("Fit to Meshes", {ImGui::GetContentRegionAvail().x, 0.0f})) {
      bool isFitted = FitColliderToMeshes(context, entity, collider);
      for (const Entity other : BeginEditingOthers(context)) {
         if (Collider* otherCollider = context.scene.TryGet<Collider>(other)) {
            isFitted |= FitColliderToMeshes(context, other, *otherCollider);
         }
      }
      result |= Widgets::GetInstantResult(isFitted);
   }
   ImGui::SetItemTooltip("Sizes and centres the shape around the meshes of this entity and the entities below it, in their bind pose. For a convex hull or mesh, chooses the collision mesh made from them.");
   if (collider.Shape == ColliderShape::ConvexHull || collider.Shape == ColliderShape::Mesh) {
      const RigidBody* body = context.scene.TryGet<RigidBody>(entity);
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      if (collider.Mesh.IsNull()) {
         ImGui::TextWrapped("Nothing collides with this until it has a collision mesh. Every imported model has one for each of its meshes that is not skinned, and one for the whole model, unless Cook Collision is off in its import settings.");
      } else if (collider.Shape == ColliderShape::Mesh && body != nullptr && body->Type != BodyType::Static) {
         ImGui::TextWrapped("Only static bodies can collide as a mesh. This one moves, so its convex hull is used instead.");
      }
   }
   return result;
}


// A CharacterController's fields, with Fit to Model, which sizes its capsule as a new controller
// is sized (see DrawAddComponent), and a warning when, as last fitted, the model's feet were not
// at the entity's origin. The capsule has no offset, since the origin is where the character
// stands, so such a model would float or sink, and only moving its meshes fixes that.
EditResult
PropertiesPanel::DrawCharacterController(const ComponentDescription& description, CharacterController& controller, const EditorContext& context) {
   EditResult result = DrawFields(description, &controller, context);
   if (ImGui::Button("Fit to Model", {ImGui::GetContentRegionAvail().x, 0.0f})) {
      bool isFitted = FitCharacter(context, controller);
      for (const Entity other : BeginEditingOthers(context)) {
         if (CharacterController* otherController = context.scene.TryGet<CharacterController>(other)) {
            isFitted |= FitCharacterToMeshes(context, other, *otherController).has_value();
         }
      }
      result |= Widgets::GetInstantResult(isFitted);
   }
   ImGui::SetItemTooltip("Sizes the capsule to the meshes of this entity and the entities below it, in their bind pose: as tall as the model, and as thick as its body.");

   // A couple of centimetres is lost in the ground, or in the gap the eye allows between feet and
   // the floor.
   constexpr float tolerance = 0.02f;
   if (m_FootOffset && m_FootOffset->entity == context.selection.GetActive() && std::abs(m_FootOffset->offset) > tolerance) {
      const float offset = m_FootOffset->offset;
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextWrapped("The model's feet are %.0f cm %s this entity's origin, which is where the character stands, so it will %s. Move its meshes (the entities below this one) to put its feet at the origin, then fit it again.", 100.0f * std::abs(offset), offset > 0.0f ? "above" : "below", offset > 0.0f ? "float above the ground" : "sink into the ground");
   }
   return result;
}


// Fits the active entity's character capsule, and remembers where the model's feet were, for the
// warning. Measuring loads each mesh asset, too slow to repeat every frame, so the warning is as of the
// last fit. Returns whether there were meshes to fit it to.
bool
PropertiesPanel::FitCharacter(const EditorContext& context, CharacterController& controller) {
   const Entity entity = context.selection.GetActive();
   m_FootOffset.reset();
   if (const std::optional<float> offset = FitCharacterToMeshes(context, entity, controller)) {
      m_FootOffset = FootOffset{.entity = entity, .offset = *offset};
   }
   return m_FootOffset.has_value();
}


EditResult
PropertiesPanel::DrawTransform(Transform& transform) {
   EditResult result;
   const PropertyTable table("Transform");
   if (!table) {
      return result;
   }

   std::array<float, 3> translation = ToArray(transform.Translation);
   MarkRow("translation");
   if (const EditResult edit = Widgets::Vec3("Translation", translation); edit) {
      transform.Translation = ToVector(translation);
      result |= edit;
   }

   MarkRow("rotation");
   result |= m_RotationEditor.Edit("Rotation", transform.Rotation);

   // Unlike the generated rows, scale resets to 1 rather than 0, which is what makes
   // Transform worth a hand-written section.
   std::array<float, 3> scale = ToArray(transform.Scale);
   MarkRow("scale");
   if (const EditResult edit = Widgets::Vec3("Scale", scale, 1.0f); edit) {
      transform.Scale = ToVector(scale);
      result |= edit;
   }
   return result;
}


EditResult
PropertiesPanel::DrawLight(Light& light) {
   EditResult result;
   const PropertyTable table("Light");
   if (!table) {
      return result;
   }

   // In LightType's order.
   static constexpr const char* typeNames[] = {"Directional", "Point", "Spot"};
   int type = static_cast<int>(light.Type);
   MarkRow("type");
   if (const EditResult edit = Widgets::Combo("Type", type, typeNames); edit) {
      light.Type = static_cast<LightType>(type);
      result |= edit;
   }

   MarkRow("color");
   result |= Widgets::LinearColor("Color", light.Color);

   // Intensities span many orders of magnitude (a candle is about 1 cd, the sun 100,000 lux),
   // so they drag on a logarithmic scale, and the unit follows the type of light.
   const bool isDirectional = light.Type == LightType::Directional;
   MarkRow("intensity");
   result |= Widgets::Float("Intensity", light.Intensity, {.speed = 0.002f, .min = 0.0f, .max = 1e6f, .format = isDirectional ? "%.1f lux" : "%.2f cd", .isLogarithmic = true});

   // Range and cone angles are shown only for the lights they apply to.
   if (!isDirectional) {
      MarkRow("range");
      result |= Widgets::OptionalFloat("Range", light.Range, 10.0f, {.speed = 0.002f, .min = 0.01f, .max = 1e4f, .format = "%.2f m", .isLogarithmic = true});
   }

   if (light.Type == LightType::Spot) {
      MarkRow("innerConeAngle");
      result |= Widgets::Angle("Inner Cone", light.InnerConeAngle, 0.0f, 90.0f);
      MarkRow("outerConeAngle");
      result |= Widgets::Angle("Outer Cone", light.OuterConeAngle, 0.0f, 90.0f);
      // The light fades from the inner angle to the outer one, so the inner cannot be wider.
      light.InnerConeAngle = std::min(light.InnerConeAngle, light.OuterConeAngle);
   }
   return result;
}


// The panorama is chosen from a list of the project's environment assets, or dropped on the
// list from the asset browser. Without one, the sky's type is chosen, and only the fields that
// type uses are shown. A scene uses one sky light, so a second is pointed out.
EditResult
PropertiesPanel::DrawSkyLight(SkyLight& skyLight, const EditorContext& context) {
   EditResult result;

   std::size_t skyLightCount = 0;
   context.scene.Each<const SkyLight>([&](Entity, const SkyLight&) {
      ++skyLightCount;
   });
   if (skyLightCount > 1) {
      const ScopedColor color(ImGuiCol_Text, Theme::Warning);
      ImGui::TextWrapped("The scene has %zu sky lights, but only one is used. Remove the others.", skyLightCount);
   }

   const PropertyTable table("SkyLight");
   if (!table) {
      return result;
   }

   const AssetDatabase& assets = context.assetDatabase;
   std::string preview = "None";
   if (!skyLight.Panorama.IsNull()) {
      const AssetInfo* asset = assets.FindAsset(skyLight.Panorama);
      preview = asset ? asset->name : std::format("Missing {}", skyLight.Panorama);
   }
   {
      const ScopedId id("Panorama");
      MarkRow("panorama");
      Widgets::SetNextRowTooltip("An HDR panorama from the project, or none for a sky of the type below. Drag one here from the asset browser.");
      Widgets::Row("Panorama");
      bool isChanged = false;
      if (ImGui::BeginCombo("##Value", preview.c_str())) {
         if (ImGui::Selectable("None", skyLight.Panorama.IsNull())) {
            skyLight.Panorama = {};
            isChanged = true;
         }
         for (const AssetSource& source : assets.GetSources()) {
            for (const AssetInfo& asset : source.assets) {
               if (asset.type != AssetType::Environment) {
                  continue;
               }
               const ScopedId assetId(&asset);
               if (ImGui::Selectable(asset.name.c_str(), asset.id == skyLight.Panorama)) {
                  skyLight.Panorama = asset.id;
                  isChanged = true;
               }
               ImGui::SetItemTooltip("%s", ToUtf8(source.path).c_str());
            }
         }
         ImGui::EndCombo();
      }
      if (ImGui::BeginDragDropTarget()) {
         if (const std::optional<AssetId> dropped = AcceptAssetDrop(assets, AssetType::Environment)) {
            skyLight.Panorama = *dropped;
            isChanged = true;
         }
         ImGui::EndDragDropTarget();
      }
      // Choosing is a single click, so it is a whole edit at once.
      result |= EditResult{.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
   }

   const bool isAtmosphere = skyLight.Panorama.IsNull() && skyLight.Type == SkyType::Atmosphere;
   if (skyLight.Panorama.IsNull()) {
      static constexpr std::array s_SkyTypeNames = {"Gradient", "Atmosphere"};
      int type = static_cast<int>(skyLight.Type);
      MarkRow("type");
      Widgets::SetNextRowTooltip("Gradient: the sky color above the horizon and the ground color below.\nAtmosphere: sunlight from the brightest directional light, scattered by air and haze.");
      const EditResult typeResult = Widgets::Combo("Sky", type, s_SkyTypeNames);
      if (typeResult.isChanged) {
         skyLight.Type = static_cast<SkyType>(type);
      }
      result |= typeResult;

      if (!isAtmosphere) {
         MarkRow("skyColor");
         result |= Widgets::LinearColor("Sky Color", skyLight.SkyColor);
      }
      MarkRow("groundColor");
      Widgets::SetNextRowTooltip(isAtmosphere ? "The ground's albedo: the fraction of light it reflects, seen below the horizon and lighting the sky from below." : "");
      result |= Widgets::LinearColor("Ground Color", skyLight.GroundColor);
      if (isAtmosphere) {
         MarkRow("airDensity");
         Widgets::SetNextRowTooltip("Air molecules, as a multiple of Earth's. They scatter blue light more than red: the blue sky and red sunsets.");
         result |= Widgets::Float("Air Density", skyLight.AirDensity, {.speed = 0.01f, .min = 0.0f, .max = 10.0f, .format = "%.2f"});
         MarkRow("haze");
         Widgets::SetNextRowTooltip("Dust and droplets, as a multiple of a clear day's. They whiten the sky and make the glow around the sun.");
         result |= Widgets::Float("Haze", skyLight.Haze, {.speed = 0.01f, .min = 0.0f, .max = 50.0f, .format = "%.2f"});

         bool hasSun = false;
         context.scene.Each<const Light>([&](Entity, const Light& light) {
            hasSun = hasSun || light.Type == LightType::Directional;
         });
         if (!hasSun) {
            const ScopedColor color(ImGuiCol_Text, Theme::Warning);
            Widgets::SetNextRowTooltip("The brightest directional light is the atmosphere's sun. Without one, the sky is lit by a 100,000 lux sun 30 degrees above the horizon, which lights nothing else.");
            Widgets::Text("Sun", "None: a default sun");
         }
      }
   }

   // Like a light's intensity, this spans orders of magnitude (a dim interior's surroundings
   // are tens of cd/m^2, a clear sky thousands), so it drags on a logarithmic scale. The
   // atmosphere's brightness comes from its sun, so it has none.
   if (!isAtmosphere) {
      MarkRow("intensity");
      Widgets::SetNextRowTooltip("The luminance of a value of 1 in the panorama, or of the sky colors.");
      result |= Widgets::Float("Intensity", skyLight.Intensity, {.speed = 0.002f, .min = 0.0f, .max = 1e6f, .format = "%.1f cd/m\xC2\xB2", .isLogarithmic = true});
   }
   MarkRow("isBackgroundVisible");
   result |= Widgets::Checkbox("Show Background", skyLight.IsBackgroundVisible);
   return result;
}


// The joint is chosen from the parent's skeleton, the one the Socket attaches to, once it has
// loaded. Until then, or with no skeleton on the parent, the name is typed, and a warning says
// why the entity is placed as an ordinary child.
EditResult
PropertiesPanel::DrawSocket(Socket& socket, const EditorContext& context) {
   EditResult result;
   const PropertyTable table("Socket");
   if (!table) {
      return result;
   }

   const Scene& scene = context.scene;
   const Entity parent = scene.GetParent(context.selection.GetActive());
   const SkeletonPose* pose = parent.IsNull() ? nullptr : scene.TryGet<SkeletonPose>(parent);
   const SkeletonAsset* skeleton = pose == nullptr ? nullptr : m_Animation.FindSkeleton(pose->Skeleton);
   const AssetId skeletonId = skeleton == nullptr ? AssetId{} : pose->Skeleton;
   if (skeletonId != m_SocketJointsSkeleton) {
      m_SocketJointsSkeleton = skeletonId;
      m_SocketJoints = skeleton == nullptr ? std::vector<JointListEntry>{} : MakeJointList(skeleton->skeleton);
   }

   if (pose == nullptr) {
      const ScopedColor warning(ImGuiCol_Text, Theme::Warning);
      Widgets::SetNextRowTooltip("A Socket attaches its entity to a joint of the skeleton (SkeletonPose) on its parent. Without one, the entity is placed as an ordinary child.");
      Widgets::Text("Skeleton", "None on the parent");
   } else {
      Widgets::Text("Skeleton", std::format("{} (on {})", DescribeAsset(context.assetDatabase, pose->Skeleton, "None"), GetEntityLabel(scene, parent)));
   }

   MarkRow("joint");
   if (skeleton == nullptr) {
      result = Widgets::InputText("Joint", socket.Joint);
   } else {
      const ScopedId id("Joint");
      Widgets::Row("Joint");
      result = JointCombo(socket.Joint, m_SocketJoints, m_JointSearch, std::format("The parent's skeleton has no joint named '{}', so the entity is placed as an ordinary child", socket.Joint));
   }
   if (const FieldComparison* comparison = m_DrawnComparison != nullptr ? m_DrawnComparison->FindField("joint") : nullptr; comparison != nullptr && comparison->unsharedCount > 0) {
      Widgets::Row("");
      DrawUnsharedNote("joint");
   }
   return result;
}


namespace {

// The name of a mesh or material, including the built-in primitives', which the project's asset
// database does not list.
std::string
DescribeMeshAsset(const AssetDatabase& assets, const AssetId id) {
   if (const AssetInfo* asset = assets.FindAsset(id)) {
      return asset->name;
   }
   if (const std::optional<std::string_view> primitive = FindPrimitiveAssetName(id)) {
      return std::string(*primitive);
   }
   return std::format("Missing {}", id);
}

}


// The mesh, and a material slot for each of its submeshes, which shows the mesh's own material
// until it is given another. Any material in the project can be chosen, or dropped from the asset
// browser: a model's own materials as well as material files, so that a material can be moved
// from one part of a model to another without making a file for it.
//
// The submeshes are only known once the mesh has loaded. Overrides for submeshes the mesh no
// longer has (it was changed in the modelling tool since) are kept, but not shown.
EditResult
PropertiesPanel::DrawMeshInstance(MeshInstance& instance, const EditorContext& context) {
   EditResult result;
   const PropertyTable table("MeshInstance");
   if (!table) {
      return result;
   }
   const AssetDatabase& assets = context.assetDatabase;
   if (instance.Mesh.IsNull()) {
      Widgets::Text("Mesh", "None");
      return result;
   }
   MarkRow("mesh");
   Widgets::Text("Mesh", DescribeMeshAsset(assets, instance.Mesh));
   ImGui::SetItemTooltip("mesh %s", std::format("{}", instance.Mesh).c_str());

   if (m_Mesh.GetId() != instance.Mesh) {
      m_Mesh = context.assetManager.Load<MeshAsset>(instance.Mesh);
   }
   const MeshAsset* mesh = m_Mesh.Get();
   if (mesh == nullptr) {
      Widgets::Text("Materials", m_Mesh.IsFailed() ? "The mesh failed to load" : "Loading...");
      return result;
   }

   // Every material in the project, named with the model it comes from, as several models'
   // materials often share names ("Material.001"). A material file's name is its file's.
   // Listed only while a list is open, as a project may have thousands.
   const auto listMaterials = [&assets] {
      std::vector<std::pair<std::string, AssetId>> choices = {{std::string(*FindPrimitiveAssetName(GetPrimitiveMaterialId())), GetPrimitiveMaterialId()}};
      for (const AssetSource& source : assets.GetSources()) {
         for (const AssetInfo& asset : source.assets) {
            if (asset.type == AssetType::Material) {
               choices.emplace_back(source.importer == AssetImporter::Material ? asset.name : std::format("{} ({})", asset.name, Filesystem::ToUtf8(source.path.filename())), asset.id);
            }
         }
      }
      return choices;
   };

   for (std::size_t i = 0; i < mesh->submeshes.size(); ++i) {
      const ScopedId id(static_cast<int>(i));
      const std::string label = mesh->submeshes.size() == 1 ? std::string("Material") : std::format("Material {}", i);
      const std::optional<AssetId>& own = mesh->submeshes[i].material;
      const std::string ownName = std::format("{} (mesh's own)", own ? DescribeMeshAsset(assets, *own) : std::string("Default"));
      const std::optional<AssetId> current = FindMaterialOverride(instance, i);

      MarkRow("materials", std::to_string(i));
      Widgets::SetNextRowTooltip("The material this part of the mesh is drawn with on this entity only. Choose one, or drag a material here from the asset browser; choose the mesh's own to undo it.");
      Widgets::Row(label.c_str());
      ImGui::SetNextItemWidth(-FLT_MIN);
      std::optional<AssetId> chosen;
      if (ImGui::BeginCombo("##Value", current ? DescribeMeshAsset(assets, *current).c_str() : ownName.c_str(), ImGuiComboFlags_HeightLarge)) {
         if (ImGui::Selectable(ownName.c_str(), !current)) {
            chosen = AssetId{};
         }
         int choiceIndex = 0;
         for (const auto& [name, choice] : listMaterials()) {
            const ScopedId choiceId(choiceIndex++);
            if (ImGui::Selectable(name.c_str(), current == choice)) {
               chosen = choice;
            }
         }
         ImGui::EndCombo();
      }
      if (ImGui::BeginDragDropTarget()) {
         if (const std::optional<AssetId> dropped = AcceptAssetDrop(assets, AssetType::Material)) {
            chosen = *dropped;
         }
         ImGui::EndDragDropTarget();
      }
      if (chosen && chosen != current.value_or(AssetId{})) {
         SetMaterialOverride(instance, i, *chosen);
         SetMaterialOverrides(context, BeginEditingOthers(context), i, *chosen);
         // A choice or a drop is a whole edit at once.
         result |= EditResult{.isChanged = true, .isStarted = true, .isFinished = true};
      }
   }
   return result;
}


// The clip is chosen from any in the project, those imported with the skeleton the Animator plays
// (its SkeletonPose's) first, and others retargeted to it (see ChooseClip). The skeleton is shown,
// to say which clips are its own, but not chosen: it is found below the Animator (see
// FindAnimatedSkeleton).
EditResult
PropertiesPanel::DrawAnimator(Animator& animator, const EditorContext& context) {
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
   const Entity skeletonEntity = FindAnimatedSkeleton(scene, context.selection.GetActive());
   const AssetId skeletonId = skeletonEntity.IsNull() ? AssetId{} : scene.Get<SkeletonPose>(skeletonEntity).Skeleton;
   const AssetInfo* skeleton = assets.FindAsset(skeletonId);
   Widgets::SetNextRowTooltip("The skeleton this Animator plays: the SkeletonPose on this entity, or the first one below it.");
   if (skeletonEntity.IsNull()) {
      const ScopedColor warning(ImGuiCol_Text, Theme::Warning);
      Widgets::Text("Skeleton", "None below this entity");
   } else {
      Widgets::Text("Skeleton", skeletonEntity == context.selection.GetActive() ? describe(skeletonId, "None") : std::format("{} (on {})", describe(skeletonId, "None"), GetEntityLabel(scene, skeletonEntity)));
   }

   // Any graph in the project is offered: which skeletons a graph suits depends on the clips in
   // it, and the animation system reports a clip that does not fit when the graph plays.
   {
      const ScopedId id("Graph");
      MarkRow("graph");
      Widgets::SetNextRowTooltip("An animation graph to play. With one, the clip below is not used. Its graph inputs are shown below once it has loaded.");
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
      result |= EditResult{.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
   }

   // With a graph, the clip and looping are the graph's business, and are shown disabled.
   ImGui::BeginDisabled(!animator.Graph.IsNull());
   {
      const ScopedId id("Clip");
      MarkRow("clip");
      Widgets::SetNextRowTooltip("A clip made for the skeleton, or none for its rest pose. Double-click a clip in the asset browser to look at it closely in the clip viewer.");
      Widgets::Row("Clip");
      const bool isChanged = ChooseClip(animator.Clip, "None (rest pose)", skeleton, assets);
      // Choosing is a single click, so it is a whole edit at once.
      result |= EditResult{.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
   }

   MarkRow("isLooping");
   result |= Widgets::Checkbox("Loop", animator.IsLooping);
   ImGui::EndDisabled();

   MarkRow("speed");
   Widgets::SetNextRowTooltip("1 plays the clip, or the graph, as authored; a negative speed plays it backwards.");
   result |= Widgets::Float("Speed", animator.Speed, {.speed = 0.01f, .min = -10.0f, .max = 10.0f, .format = "%.2fx"});

   MarkRow("isRootMotionApplied");
   Widgets::SetNextRowTooltip("Whether the animation's root motion moves the entity in play mode. Off, clips play in place and gameplay moves the character (see PlayerCharacter's Speed Input Source).");
   result |= Widgets::Checkbox("Apply Root Motion", animator.IsRootMotionApplied);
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
EditResult
PropertiesPanel::DrawGraphInputs(Animator& animator, const EditorContext& context) {
   EditResult result;
   // Without a graph there are no inputs to give values to. Any values the Animator has are kept
   // (and saved), for when a graph is chosen again, but not shown.
   if (animator.Graph.IsNull()) {
      return result;
   }
   const AnimationGraphInstance* instance = m_Animation.FindGraphInstance(context.scene, context.selection.GetActive());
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
   DrawUnsharedNote("inputs");
   const PropertyTable table("GraphInputs");
   if (!table) {
      return result;
   }

   // Every row is a value with a button after it, Reset or Remove (see OverrideRows).
   OverrideRows rows;
   const auto drawButton = [&](const char* label, const bool isEnabled) {
      const bool isClicked = rows.DrawButton(label, isEnabled);
      result |= Widgets::GetInstantResult(isClicked);
      return isClicked;
   };

   // Draws one number and reports the edit. The value is limited and shown with a unit as the
   // graph's input asks (none for a value the graph has no input for), as the graph editor shows
   // its default. A Bool input's value, held as 1 or 0, is shown as a checkbox.
   const auto drawRow = [&](const std::string& name, float& value, const AnimationGraphInput* input, const bool /*isMuted*/, const char* buttonLabel, const bool isButtonEnabled) -> bool {
      const ScopedId id(name.c_str());
      MarkRow("inputs", name);
      rows.BeginRow(name.c_str());
      {
         // std::optional<ScopedColor> muted;
         // if (isMuted) {
         //    muted.emplace(ImGuiCol_Text, Theme::TextMuted);
         // }
         if (input != nullptr && input->type == AnimationValueType::Bool) {
            bool isOn = value != 0.0f;
            const bool isChanged = ImGui::Checkbox("##Value", &isOn);
            if (isChanged) {
               value = isOn ? 1.0f : 0.0f;
            }
            result |= Widgets::GetInstantResult(isChanged);
         } else {
            const float min = input != nullptr ? input->min : 0.0f;
            const float max = input != nullptr ? input->max : 0.0f;
            const std::string format = MakeFloatFormat(input != nullptr ? std::string_view(input->unit) : std::string_view());
            // Clamp only with limits: AlwaysClamp includes ClampZeroRange, so with none (min ==
            // max == 0) it would clamp every value to zero.
            result |= Widgets::FloatValue("##Value", value, {.speed = 0.01f, .min = min, .max = max, .format = format.c_str()});
         }
      }
      return drawButton(buttonLabel, isButtonEnabled);
   };

   // Draws one Vector3 or Quaternion, held as four floats (see AnimationVectorInput), and reports
   // the edit. A Quaternion is shown as angles in degrees, as a Transform's rotation is.
   const auto drawVectorRow = [&](const std::string& name, std::array<float, 4>& value, const AnimationVectorType type, const bool /*isMuted*/, const char* buttonLabel, const bool isButtonEnabled) -> bool {
      const ScopedId id(name.c_str());
      MarkRow(type == AnimationVectorType::Vector3 ? "vector3Inputs" : "quaternionInputs", name);
      rows.BeginRow(name.c_str());
      {
         // std::optional<ScopedColor> muted;
         // if (isMuted) {
         //    muted.emplace(ImGuiCol_Text, Theme::TextMuted);
         // }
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
      return drawButton(buttonLabel, isButtonEnabled);
   };

   // Draws one clip, chosen from those made for the skeleton the Animator plays, and reports the
   // edit.
   const AssetInfo* skeleton = FindAnimatedSkeletonAsset(context.scene, context.assetDatabase, context.selection.GetActive());
   const auto drawClipRow = [&](const std::string& name, AssetId& clip, const bool /*isMuted*/, const char* buttonLabel, const bool isButtonEnabled) -> bool {
      const ScopedId id(name.c_str());
      MarkRow("clipInputs", name);
      rows.BeginRow(name.c_str());
      {
         // std::optional<ScopedColor> muted;
         // if (isMuted) {
         //    muted.emplace(ImGuiCol_Text, Theme::TextMuted);
         // }
         const bool isChanged = ChooseClip(clip, "None (rest pose)", skeleton, context.assetDatabase);
         result |= EditResult{.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
      }
      return drawButton(buttonLabel, isButtonEnabled);
   };

   // Draws one IK target, the entity it follows, and reports the edit.
   const auto drawTargetRow = [&](const std::string& name, Id& target, const bool /*isMuted*/, const char* buttonLabel, const bool isButtonEnabled) -> bool {
      const ScopedId id(name.c_str());
      MarkRow("targets", name);
      rows.BeginRow(name.c_str());
      {
         // std::optional<ScopedColor> muted;
         // if (isMuted) {
         //    muted.emplace(ImGuiCol_Text, Theme::TextMuted);
         // }
         const bool isChanged = ChooseEntity(target, context.scene);
         result |= EditResult{.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
      }
      return drawButton(buttonLabel, isButtonEnabled);
   };

   for (const AnimationGraphInput& input : inputs) {
      // A trigger has no value to set, only a moment to fire it in: firing it is not an edit of
      // the scene, so it is neither saved nor undone.
      if (input.type == AnimationValueType::Trigger) {
         const ScopedId id(input.name.c_str());
         Widgets::Row(input.name.c_str());
         if (ImGui::Button(PKZL_ICON_LIGHTNING " Fire")) {
            animator.Triggers.push_back(input.name);
            for (const Entity other : m_Others) {
               if (Animator* otherAnimator = context.scene.TryGet<Animator>(other); otherAnimator != nullptr && otherAnimator->Graph == animator.Graph) {
                  otherAnimator->Triggers.push_back(input.name);
               }
            }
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
      } else if (value != before) {
         if (isVector3) {
            animator.Vector3Inputs[input.name] = rtm::vector_load3(value.data());
         } else {
            animator.QuaternionInputs[input.name] = rtm::quat_load(value.data());
         }
         m_MultiEdit.CopyGraphVector(context.scene, BeginEditingOthers(context), animator.Graph, input, before, value, m_RotationEditor.GetLastEdit());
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


// A button that lists the registered components that any of the selected entities does not have yet,
// and adds the one chosen, with its default values, to each that lacks it (a Collider or
// CharacterController is then fitted to the entity's meshes). Core components are never listed, since
// every entity has them, and nor is Name, which the heading adds.
const ComponentDescription*
PropertiesPanel::DrawAddComponent(const EditorContext& context) {
   const float width = ImGui::GetContentRegionAvail().x;
   {
      // Adding a component is the main thing to do from here, so the button has the accent, as
      // the launcher's New Project button does.
      const ScopedColor button(ImGuiCol_Button, Theme::Accent);
      const ScopedColor hovered(ImGuiCol_ButtonHovered, Theme::AccentHovered);
      const ScopedColor active(ImGuiCol_ButtonActive, Theme::AccentActive);
      if (ImGui::Button(PKZL_ICON_PLUS " Add Component", {width, 0.0f})) {
         ImGui::OpenPopup("AddComponent");
      }
   }
   if (!ImGui::BeginPopup("AddComponent")) {
      return nullptr;
   }
   std::vector<Entity> entities = m_Others;
   entities.push_back(context.selection.GetActive());
   const ComponentDescription* added = nullptr;
   bool isAnyListed = false;
   for (const ComponentDescription& description : context.components.GetComponents()) {
      if (description.isCore || description.type == typeid(Name) || description.type == typeid(PrefabInstance) || description.type == typeid(PrefabSource)) {
         continue;
      }
      const bool isOnAll = std::ranges::all_of(entities, [&](const Entity entity) {
         return description.has(context.scene, entity);
      });
      if (isOnAll) {
         continue;
      }
      isAnyListed = true;
      if (ImGui::MenuItem(description.label.c_str())) {
         BeginEditingOthers(context);
         added = &description;
         // A collider or character starts out sized to the entity's meshes, rather than as a 1 m
         // box or a 1.8 m capsule, which would rarely fit a model.
         for (const Entity entity : AddMissingComponent(context.scene, description, entities)) {
            if (description.type == typeid(Collider)) {
               FitColliderToMeshes(context, entity, context.scene.Get<Collider>(entity));
            } else if (description.type == typeid(CharacterController)) {
               CharacterController& controller = context.scene.Get<CharacterController>(entity);
               if (entity == context.selection.GetActive()) {
                  FitCharacter(context, controller);
               } else {
                  FitCharacterToMeshes(context, entity, controller);
               }
            }
         }
      }
   }
   if (!isAnyListed) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextUnformatted(m_Others.empty() ? "The entity has every component" : "The entities have every component");
   }
   ImGui::EndPopup();
   return added;
}

}
