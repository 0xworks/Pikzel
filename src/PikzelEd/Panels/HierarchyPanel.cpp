#include "PikzelEd/Panels/HierarchyPanel.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/UI/Scoped.h"
#include "PikzelEd/UI/Theme.h"

#include <vector>

namespace Pikzel {

HierarchyPanel::HierarchyPanel()
: Panel("Hierarchy") {}


void HierarchyPanel::OnImGui(EditorContext& context) {
   const Scene& scene = context.scene;

   // The roots are the entities without a parent; each draws its children beneath it. They
   // are gathered first, rather than drawn from inside Each, so that nothing a click does
   // can change the scene's storage while it is being iterated (see docs/Scene.md).
   //
   // The order is the order the scene stores entities in, which is not meaningful and changes
   // as entities come and go. A stable, user-controlled order needs a sibling index the scene
   // does not have yet.
   std::vector<Entity> roots;
   scene.Each<const Hierarchy>([&](const Entity entity, const Hierarchy& hierarchy) {
      if (hierarchy.Parent.IsNull()) {
         roots.push_back(entity);
      }
   });

   for (const Entity root : roots) {
      DrawEntity(context, root);
   }

   // Clicking empty space clears the selection.
   if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsAnyItemHovered()) {
      context.selection = {};
   }
}


void HierarchyPanel::DrawEntity(EditorContext& context, const Entity entity) {
   const Scene& scene = context.scene;
   const bool hasChildren = !scene.Get<Hierarchy>(entity).FirstChild.IsNull();

   ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanFullWidth | ImGuiTreeNodeFlags_DrawLinesToNodes;
   if (!hasChildren) {
      flags |= ImGuiTreeNodeFlags_Leaf;
   }
   if (entity == context.selection) {
      flags |= ImGuiTreeNodeFlags_Selected;
   }

   // The entity's handle is its ID within the tree, so a node stays open when it is renamed.
   const ScopedId id(static_cast<int>(entity.GetHandle()));
   // Unnamed entities are greyed out, as the placeholder is in the properties panel.
   const Name* name = scene.TryGet<Name>(entity);
   const bool isNamed = name != nullptr && !name->Value.empty();
   bool isOpen = false;
   {
      const ScopedColor color(ImGuiCol_Text, isNamed ? Theme::Text : Theme::TextDisabled);
      isOpen = ImGui::TreeNodeEx("##Entity", flags, "%s", isNamed ? name->Value.c_str() : UnnamedEntityLabel);
   }
   if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) {
      context.selection = entity;
   }

   if (isOpen) {
      scene.ForEachChild(entity, [&](const Entity child) {
         DrawEntity(context, child);
      });
      ImGui::TreePop();
   }
}

}
