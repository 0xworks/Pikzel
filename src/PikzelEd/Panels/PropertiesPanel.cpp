#include "PikzelEd/Panels/PropertiesPanel.h"
#include "Pikzel/Asset/AssetDatabase.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Environment.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/Panels/AssetBrowserPanel.h"
#include "PikzelImGui/FieldWidgets.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <format>
#include <optional>
#include <string>

namespace Pikzel {

namespace {

std::array<float, 3> ToArray(const rtm::vector4f& vector) {
   std::array<float, 3> result = {};
   rtm::vector_store3(vector, result.data());
   return result;
}


rtm::vector4f ToVector(const std::array<float, 3>& value) {
   return rtm::vector_load3(value.data());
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
   if (description.type == typeid(Animator)) {
      return DrawAnimator(*static_cast<Animator*>(component), context);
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
      result |= DrawField(field, component, m_RotationEditor, &assets);
   }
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


// The clip is chosen from those made for the Animator's skeleton: the clips imported from the
// same model, until retargeting lets one skeleton's clips play on another. A clip dropped from
// the asset browser is taken whatever it was made for, and the animation system reports it if
// it does not fit. The skeleton is shown but not chosen; it comes from the model.
EditResult PropertiesPanel::DrawAnimator(Animator& animator, const EditorContext& context) {
   EditResult result;
   const PropertyTable table("Animator");
   if (!table) {
      return result;
   }

   const AssetDatabase& assets = context.assetDatabase;
   const auto describe = [&](const AssetId id, const char* none) {
      if (id.IsNull()) {
         return std::string(none);
      }
      const AssetInfo* asset = assets.FindAsset(id);
      return asset ? asset->name : std::format("Missing {}", id);
   };
   const AssetInfo* skeleton = assets.FindAsset(animator.Skeleton);
   Widgets::Text("Skeleton", describe(animator.Skeleton, "None"));

   {
      const ScopedId id("Clip");
      Widgets::Row("Clip");
      bool isChanged = false;
      if (ImGui::BeginCombo("##Value", describe(animator.Clip, "None (rest pose)").c_str())) {
         if (ImGui::Selectable("None (rest pose)", animator.Clip.IsNull())) {
            animator.Clip = {};
            isChanged = true;
         }
         if (skeleton != nullptr) {
            for (const AssetSource& source : assets.GetSources()) {
               if (source.id != skeleton->sourceId) {
                  continue;
               }
               for (const AssetInfo& asset : source.assets) {
                  if (asset.type != AssetType::Clip) {
                     continue;
                  }
                  const ScopedId assetId(&asset);
                  if (ImGui::Selectable(asset.name.c_str(), asset.id == animator.Clip)) {
                     animator.Clip = asset.id;
                     isChanged = true;
                  }
               }
            }
         }
         ImGui::EndCombo();
      }
      if (ImGui::BeginDragDropTarget()) {
         if (const std::optional<AssetId> dropped = AcceptAssetDrop(assets, AssetType::Clip)) {
            animator.Clip = *dropped;
            isChanged = true;
         }
         ImGui::EndDragDropTarget();
      }
      ImGui::SetItemTooltip("A clip made for the skeleton, or none for its rest pose. The timeline panel plays, pauses and scrubs it.");
      // Choosing is a single click, so it is a whole edit at once.
      result |= EditResult{.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
   }

   result |= Widgets::Float("Speed", animator.Speed, {.speed = 0.01f, .min = -10.0f, .max = 10.0f, .format = "%.2fx"});
   ImGui::SetItemTooltip("1 plays the clip as authored; a negative speed plays it backwards.");
   result |= Widgets::Checkbox("Loop", animator.IsLooping);
   result |= DrawSkeletonEntity(animator, context);
   return result;
}


// The skeleton entity is chosen from the Animator's entity and its descendants, indented by
// depth, as the skeleton's pose is placed relative to it and must move with the character. One
// that is neither (it was deleted, or moved elsewhere in the hierarchy) is shown as a warning;
// the pose is then placed relative to the Animator's own entity.
EditResult PropertiesPanel::DrawSkeletonEntity(Animator& animator, const EditorContext& context) {
   const Scene& scene = context.scene;
   const Entity entity = context.selection;
   const Entity skeletonEntity = FindSkeletonEntity(scene, entity, animator);

   const ScopedId id("SkeletonEntity");
   Widgets::Row("Skeleton Entity");
   std::string preview;
   if (skeletonEntity.IsNull()) {
      const Entity named = scene.FindEntity(animator.SkeletonEntity);
      preview = named.IsNull() ? std::format("Missing {}", animator.SkeletonEntity) : std::format("{} (not below this entity)", GetEntityLabel(scene, named));
   } else {
      preview = skeletonEntity == entity ? "This entity" : GetEntityLabel(scene, skeletonEntity);
   }
   bool isChanged = false;
   // Only the preview is in the warning color, not the list it opens.
   std::optional<ScopedColor> warning;
   if (skeletonEntity.IsNull()) {
      warning.emplace(ImGuiCol_Text, Theme::Warning);
   }
   const bool isOpen = ImGui::BeginCombo("##Value", preview.c_str());
   warning.reset();
   if (isOpen) {
      if (ImGui::Selectable("This entity", animator.SkeletonEntity.Value == 0)) {
         animator.SkeletonEntity = {};
         isChanged = true;
      }
      const auto drawDescendants = [&](const auto& self, const Entity parent, const int depth) -> void {
         scene.ForEachChild(parent, [&](const Entity child) {
            const ScopedId childId(static_cast<int>(child.GetHandle()));
            const Id childEntityId = scene.Get<Id>(child);
            const std::string label = std::string(static_cast<std::size_t>(depth) * 2, ' ') + GetEntityLabel(scene, child);
            if (ImGui::Selectable(label.c_str(), childEntityId == animator.SkeletonEntity)) {
               animator.SkeletonEntity = childEntityId;
               isChanged = true;
            }
            self(self, child, depth + 1);
         });
      };
      drawDescendants(drawDescendants, entity, 1);
      ImGui::EndCombo();
   }
   ImGui::SetItemTooltip("The entity the skeleton hangs from: the pose is placed relative to it. For an imported model, the node above the skeleton's root joint, often named \"Armature\".");
   // Choosing is a single click, so it is a whole edit at once.
   return EditResult{.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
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
