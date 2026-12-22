#include "PikzelEd/Panels/HierarchyPanel.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/EntityEdits.h"
#include "PikzelImGui/AssetDragDrop.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"

// ScrollToItem is part of ImGui's internal API, announced to become public. It scrolls only
// when the item is out of view, which SetScrollHereY cannot tell. The window-wide drop target
// (BeginDragDropTargetCustom) is internal too.
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

// Call between BeginDragDropTarget and EndDragDropTarget. Returns the entity dropped on
// newParent (null for the empty space that stands for "no parent") once the mouse is
// released, if it may be moved there.
//
// A target that rejects the entity still claims the drop, without highlighting itself, and
// shows a "not allowed" cursor. Otherwise the drop would fall through to the larger target
// behind it, the whole window, and dropping an entity onto one of its own descendants would
// make it a root.
Entity
AcceptEntityDrop(const EditorContext& context, const Entity newParent) {
   const ImGuiPayload* peek = ImGui::AcceptDragDropPayload(EntityPayloadType, ImGuiDragDropFlags_AcceptPeekOnly);
   if (peek == nullptr) {
      return {};
   }
   Id id;
   std::memcpy(&id, peek->Data, sizeof(id));
   const Entity entity = context.scene.FindEntity(id);
   if (entity.IsNull() || !CanReparent(context, entity, newParent)) {
      ImGui::AcceptDragDropPayload(EntityPayloadType, ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
      ImGui::SetMouseCursor(ImGuiMouseCursor_NotAllowed);
      return {};
   }
   const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(EntityPayloadType);
   return payload != nullptr && payload->IsDelivery() ? entity : Entity();
}


// The assets that can be dropped into the scene: models, as new entities, and prefabs, as
// instances.
constexpr std::array SceneAssetTypes = {AssetType::Model, AssetType::Prefab};


bool
IsPrefab(const EditorContext& context, const AssetId asset) {
   const AssetInfo* info = context.assetDatabase.FindAsset(asset);
   return info != nullptr && info->type == AssetType::Prefab;
}

}


HierarchyPanel::HierarchyPanel()
: Panel("Hierarchy", PKZL_ICON_TREE_STRUCTURE) {}


void
HierarchyPanel::OnImGui(EditorContext& context) {
   const Scene& scene = context.scene;

   // A selection made elsewhere is revealed: its ancestors are opened as the tree is drawn,
   // and the tree is scrolled to it once it has been drawn (see DrawEntity).
   m_AncestorsToOpen.clear();
   m_IsScrollToSelectionPending = false;
   if (context.selection != m_KnownSelection && scene.IsValid(context.selection)) {
      for (Entity ancestor = scene.GetParent(context.selection); !ancestor.IsNull(); ancestor = scene.GetParent(ancestor)) {
         m_AncestorsToOpen.push_back(ancestor);
      }
      m_IsScrollToSelectionPending = true;
   }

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

   // Right-clicking empty space offers to create a root entity, except in a prefab, which keeps
   // its one root (see IsPrefabRoot).
   if (!context.isPrefab && ImGui::BeginPopupContextWindow("HierarchyContext", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
      if (ImGui::MenuItem(PKZL_ICON_PLUS_SQUARE " Create Entity")) {
         m_PendingEdit = {.kind = PendingEdit::Kind::Create};
      }
      DrawCreatePrimitiveMenu("Create Primitive", {});
      ImGui::EndPopup();
   }

   // The whole window is a drop target that makes the dropped entity a root (refused in a
   // prefab). Where targets overlap, ImGui gives the drop to the smallest, so an entity's own
   // node takes precedence over this one.
   ImGuiWindow* window = ImGui::GetCurrentWindow();
   if (ImGui::BeginDragDropTargetCustom(window->InnerRect, window->ID)) {
      if (const Entity dropped = AcceptEntityDrop(context, {}); !dropped.IsNull()) {
         m_PendingEdit = {.kind = PendingEdit::Kind::Reparent, .entity = dropped};
      }
      // A model or prefab dragged from the asset browser is added as a root, or under a prefab's
      // root.
      if (const std::optional<AssetId> asset = AcceptAssetDrop(context.assetDatabase, SceneAssetTypes)) {
         m_PendingEdit = {.kind = IsPrefab(context, *asset) ? PendingEdit::Kind::AddPrefab : PendingEdit::Kind::AddModel, .parent = GetTopLevelParent(context), .model = *asset};
      }
      ImGui::EndDragDropTarget();
   }

   // Includes selections made by clicking in the panel this frame, so they are not revealed.
   // An edit made below changes the selection afterwards, so the entity it creates or moves
   // is revealed next frame, which opens its new parent.
   m_KnownSelection = context.selection;

   ApplyPendingEdit(context);
}


void
HierarchyPanel::DrawEntity(EditorContext& context, const Entity entity) {
   const Scene& scene = context.scene;
   const bool hasChildren = !scene.Get<Hierarchy>(entity).FirstChild.IsNull();

   ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanFullWidth | ImGuiTreeNodeFlags_DrawLinesToNodes | ImGuiTreeNodeFlags_FramePadding;
   if (!hasChildren) {
      flags |= ImGuiTreeNodeFlags_Leaf;
   }
   if (entity == context.selection) {
      flags |= ImGuiTreeNodeFlags_Selected;
   }
   // ImGui remembers each node's open state, so an ancestor opened here stays open.
   if (std::ranges::contains(m_AncestorsToOpen, entity)) {
      ImGui::SetNextItemOpen(true);
   }

   // The entity's handle is its ID within the tree, so a node stays open when it is renamed.
   const ScopedId id(static_cast<int>(entity.GetHandle()));
   // Unnamed entities are greyed out, as the placeholder is in the properties panel.
   const Name* name = scene.TryGet<Name>(entity);
   const bool isNamed = name != nullptr && !name->Value.empty();
   bool isOpen = false;
   {
      // Rows normally sit ItemSpacing.y apart, and the gap between them belongs to the
      // window-wide drop target, so dragging down a list of nodes would flicker between "make
      // child" and "make root". Moving the spacing into the row's own padding keeps the same
      // row pitch but makes the rows touch, so there is no gap to hover.
      const ImGuiStyle& style = ImGui::GetStyle();
      const ScopedStyle padding(ImGuiStyleVar_FramePadding, ImVec2(style.FramePadding.x, style.ItemSpacing.y * 0.5f));
      const ScopedStyle spacing(ImGuiStyleVar_ItemSpacing, ImVec2(style.ItemSpacing.x, 0.0f));
      // Entities of prefab instances are drawn in the accent's lighter shade, as Unity and Godot
      // mark theirs, so that what follows a prefab can be told from what does not. Entities added
      // to an instance are not: they are the instance's own.
      const ImVec4 textColor = !isNamed ? Theme::TextDisabled : (scene.Has<PrefabSource>(entity) ? Theme::BrandIndigoLight : Theme::Text);
      const ScopedColor color(ImGuiCol_Text, textColor);
      isOpen = ImGui::TreeNodeEx("##Entity", flags, "%s", isNamed ? name->Value.c_str() : UnnamedEntityLabel);
   }
   // Right-clicking selects too, so the context menu acts on what is selected.
   if ((ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) || ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
      context.selection = entity;
   }
   DrawEntityContextMenu(context, entity);
   DrawEntityDragAndDrop(context, entity);
   // Scrolls only if the node is out of view, and then centres it, so there is context
   // around it. The scroll takes effect next frame, when the window is laid out again.
   if (m_IsScrollToSelectionPending && entity == context.selection) {
      ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleCenterY);
      m_IsScrollToSelectionPending = false;
   }

   if (isOpen) {
      scene.ForEachChild(entity, [&](const Entity child) {
         DrawEntity(context, child);
      });
      ImGui::TreePop();
   }
}


void
HierarchyPanel::DrawEntityContextMenu(EditorContext& context, const Entity entity) {
   if (!ImGui::BeginPopupContextItem()) {
      return;
   }
   // Prefab actions first: on an instance's entity, its prefab; on any entity, making one.
   if (const Entity instanceRoot = FindPrefabInstanceRoot(context.scene, entity); !instanceRoot.IsNull()) {
      if (instanceRoot != entity && ImGui::MenuItem(PKZL_ICON_CUBE " Select Prefab Instance")) {
         context.selection = instanceRoot;
      }
      if (ImGui::MenuItem(PKZL_ICON_PENCIL_SIMPLE " Open Prefab")) {
         context.prefabRequest = {.kind = PrefabRequest::Kind::Open, .entity = instanceRoot};
      }
   }
   if (!context.isPrefab) {
      if (ImGui::MenuItem(PKZL_ICON_PACKAGE " Create Prefab")) {
         context.prefabRequest = {.kind = PrefabRequest::Kind::Create, .entity = entity};
      }
      ImGui::SetItemTooltip("Saves the entity and its descendants as a prefab in Assets/Prefabs, and makes them an instance of it");
   }
   ImGui::Separator();
   if (ImGui::MenuItem(PKZL_ICON_PLUS_SQUARE " Create Child Entity")) {
      m_PendingEdit = {.kind = PendingEdit::Kind::Create, .parent = entity};
   }
   DrawCreatePrimitiveMenu("Create Child Primitive", entity);
   const bool isPrefabRoot = IsPrefabRoot(context, entity);
   if (ImGui::MenuItem(PKZL_ICON_COPY " Duplicate", "Ctrl+D", false, !isPrefabRoot)) {
      m_PendingEdit = {.kind = PendingEdit::Kind::Duplicate, .entity = entity};
   }
   if (ImGui::MenuItem(PKZL_ICON_TRASH " Delete", "Del", false, !isPrefabRoot)) {
      m_PendingEdit = {.kind = PendingEdit::Kind::Delete, .entity = entity};
   }
   if (isPrefabRoot) {
      ImGui::SetItemTooltip("A prefab has exactly one root entity, which cannot be deleted or duplicated");
   }
   ImGui::EndPopup();
}


void
HierarchyPanel::DrawCreatePrimitiveMenu(const char* label, const Entity parent) {
   if (!ImGui::BeginMenu(label)) {
      return;
   }
   for (const PrimitiveShape shape : AllPrimitiveShapes) {
      if (ImGui::MenuItem(std::string(GetPrimitiveName(shape)).c_str())) {
         m_PendingEdit = {.kind = PendingEdit::Kind::CreatePrimitive, .parent = parent, .shape = shape};
      }
   }
   ImGui::EndMenu();
}


// Each node is both a drag source, carrying its entity's Id, and a drop target that makes the
// dropped entity its child.
void
HierarchyPanel::DrawEntityDragAndDrop(const EditorContext& context, const Entity entity) {
   const Scene& scene = context.scene;
   if (ImGui::BeginDragDropSource()) {
      const Id id = scene.Get<Id>(entity);
      ImGui::SetDragDropPayload(EntityPayloadType, &id, sizeof(id));
      ImGui::TextUnformatted(GetEntityLabel(scene, entity).c_str());
      ImGui::EndDragDropSource();
   }
   if (ImGui::BeginDragDropTarget()) {
      if (const Entity dropped = AcceptEntityDrop(context, entity); !dropped.IsNull()) {
         m_PendingEdit = {.kind = PendingEdit::Kind::Reparent, .entity = dropped, .parent = entity};
      }
      // A model or prefab dropped on an entity is added as its last child.
      if (const std::optional<AssetId> asset = AcceptAssetDrop(context.assetDatabase, SceneAssetTypes)) {
         m_PendingEdit = {.kind = IsPrefab(context, *asset) ? PendingEdit::Kind::AddPrefab : PendingEdit::Kind::AddModel, .parent = entity, .model = *asset};
      }
      ImGui::EndDragDropTarget();
   }

   // ImGui never makes an item a target for its own drag, so without this, dropping a node
   // back onto itself would fall through to the window-wide target and make the entity a
   // root. A separate target over the node's rectangle claims that drop and does nothing,
   // which is what dragging a node and letting go where it started should do.
   const ImGuiPayload* payload = ImGui::GetDragDropPayload();
   if (payload != nullptr && payload->SourceId == ImGui::GetItemID()) {
      if (ImGui::BeginDragDropTargetCustom(ImRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax()), ImGui::GetID("##DropOnSelf"))) {
         ImGui::AcceptDragDropPayload(EntityPayloadType, ImGuiDragDropFlags_AcceptNoDrawDefaultRect);
         ImGui::EndDragDropTarget();
      }
   }
}


void
HierarchyPanel::ApplyPendingEdit(EditorContext& context) {
   const PendingEdit edit = std::exchange(m_PendingEdit, {});
   switch (edit.kind) {
      case PendingEdit::Kind::None:
         break;
      case PendingEdit::Kind::Create:
         CreateEntity(context, edit.parent);
         break;
      case PendingEdit::Kind::CreatePrimitive:
         CreatePrimitive(context, edit.shape, edit.parent);
         break;
      case PendingEdit::Kind::Duplicate:
         DuplicateEntity(context, edit.entity);
         break;
      case PendingEdit::Kind::Delete:
         DeleteEntity(context, edit.entity);
         break;
      case PendingEdit::Kind::Reparent:
         ReparentEntity(context, edit.entity, edit.parent);
         context.selection = edit.entity;
         break;
      case PendingEdit::Kind::AddModel:
         InstantiateModelAsset(context, edit.model, edit.parent);
         break;
      case PendingEdit::Kind::AddPrefab:
         InstantiatePrefabAsset(context, edit.model, edit.parent);
         break;
   }
}

}
