#include "PikzelEd/Panels/HierarchyPanel.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/EntityCommandControls.h"
#include "PikzelEd/EntityEdits.h"
#include "PikzelImGui/AssetDragDrop.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"

#include <misc/cpp/imgui_stdlib.h>

// ScrollToItem is part of ImGui's internal API, announced to become public. It scrolls only
// when the item is out of view, which SetScrollHereY cannot tell. The window-wide drop target
// (BeginDragDropTargetCustom) is internal too.
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstddef>
#include <cstring>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

// The entities that dragging entity moves: the whole selection if it is one of it, else it alone. The
// drag itself carries only entity, which is all that other targets, such as a field that refers to
// an entity, have a use for.
std::vector<Entity>
GetDraggedEntities(const EditorContext& context, const Entity entity) {
   if (!context.selection.Contains(entity)) {
      return {entity};
   }
   const std::span<const Entity> selected = context.selection.GetEntities();
   return {selected.begin(), selected.end()};
}


// Where an entity dragged over a row would go: see MoveEntities.
struct DropPlace {
   Entity parent;
   Entity nextSibling;
   // Where to start a line between two rows, indented as the entity would be. Empty to highlight the row
   // itself.
   std::optional<ImVec2> lineStart;
};


// Where an entity dropped on the row just drawn, entity's, goes. The middle half of the row makes it the
// entity's last child. The quarters at the top and bottom, with those of the rows above and below, stand
// for the place between the rows. Below an open node, that is the start of its children: to go after the
// node instead, drop above the row that follows its last descendant, or at the end of the parent's
// children by dropping on the parent. firstShownChild is null if the node is not open. rowX is where the
// row starts, indented.
DropPlace
GetDropPlace(const EditorContext& context, const Entity entity, const Entity firstShownChild, const float rowX) {
   const float top = ImGui::GetItemRectMin().y;
   const float bottom = ImGui::GetItemRectMax().y;
   const float edge = (bottom - top) * 0.25f;
   const float mouse = ImGui::GetIO().MousePos.y;
   const Hierarchy& hierarchy = context.scene.Get<const Hierarchy>(entity);
   // There is no place beside a prefab's one root (see IsPrefabRoot), so all of its row stands for it.
   const bool hasSiblings = !IsPrefabRoot(context, entity);
   if (mouse < top + edge && hasSiblings) {
      return {.parent = hierarchy.Parent, .nextSibling = entity, .lineStart = ImVec2(rowX, top)};
   }
   if (mouse >= bottom - edge) {
      if (!firstShownChild.IsNull()) {
         return {.parent = entity, .nextSibling = firstShownChild, .lineStart = ImVec2(rowX + ImGui::GetStyle().IndentSpacing, bottom)};
      }
      if (hasSiblings) {
         return {.parent = hierarchy.Parent, .nextSibling = hierarchy.NextSibling, .lineStart = ImVec2(rowX, bottom)};
      }
   }
   return {.parent = entity};
}


// Call between BeginDragDropTarget and EndDragDropTarget. Returns the entity dropped, to go to place, once
// the mouse is released, if it, and any entities dragged with it, may be moved there.
//
// A target that rejects the entity still claims the drop, without highlighting itself, and
// shows a "not allowed" cursor, with the reason in a tooltip. Otherwise the drop would
// fall through to the larger target behind it, the whole window, and dropping an entity onto one
// of its own descendants would make it a root.
Entity
AcceptEntityDrop(const EditorContext& context, const DropPlace& place) {
   const ImGuiPayload* peek = ImGui::AcceptDragDropPayload(EntityPayloadType, ImGuiDragDropFlags_AcceptPeekOnly);
   if (peek == nullptr) {
      return {};
   }
   Id id;
   std::memcpy(&id, peek->Data, sizeof(id));
   const Entity entity = context.scene.FindEntity(id);
   const std::string_view refusal = entity.IsNull() ? "The entity no longer exists" : GetMoveRefusal(context, GetDraggedEntities(context, entity), place.parent, place.nextSibling);
   if (!refusal.empty()) {
      // The last tooltip drawn in a frame is the one shown. The drag's source draws its own, which would
      // come after this one, and hide it, if the source is a row further down.
      ImGui::AcceptDragDropPayload(EntityPayloadType, ImGuiDragDropFlags_AcceptNoDrawDefaultRect | ImGuiDragDropFlags_AcceptNoPreviewTooltip);
      ImGui::SetMouseCursor(ImGuiMouseCursor_NotAllowed);
      if (ImGui::BeginTooltip()) {
         ImGui::TextColored(Theme::Warning, "%s", std::string(refusal).c_str());
         ImGui::EndTooltip();
      }
      return {};
   }
   if (place.lineStart) {
      ImGui::GetWindowDrawList()->AddLine(*place.lineStart, ImVec2(ImGui::GetItemRectMax().x, place.lineStart->y), ImGui::GetColorU32(ImGuiCol_DragDropTarget), 2.0f);
   }
   const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(EntityPayloadType, place.lineStart ? ImGuiDragDropFlags_AcceptNoDrawDefaultRect : ImGuiDragDropFlags_None);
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
   DrawSearch(context);

   // A selection made elsewhere is revealed: its ancestors are opened as the tree is drawn,
   // and the tree is scrolled to it once it has been drawn (see DrawEntity).
   m_AncestorsToOpen.clear();
   m_IsScrollToSelectionPending = false;
   const Entity active = context.selection.GetActive();
   if (active != m_KnownActive) {
      m_RangeAnchor = active;
      if (scene.IsValid(active)) {
         for (Entity ancestor = scene.GetParent(active); !ancestor.IsNull(); ancestor = scene.GetParent(ancestor)) {
            m_AncestorsToOpen.push_back(ancestor);
         }
         m_IsScrollToSelectionPending = true;
      }
   }

   // In a window of its own, so that the search box stays in place when the tree is scrolled.
   if (ImGui::BeginChild("##Tree")) {
      DrawTree(context);
   }
   ImGui::EndChild();

   // Includes selections made by clicking in the panel this frame, so they are not revealed.
   // An edit made below changes the selection afterwards, so the entity it creates or moves
   // is revealed next frame, which opens its new parent.
   m_KnownActive = context.selection.GetActive();

   ApplyPendingEdit(context);
}


void
HierarchyPanel::DrawSearch(const EditorContext& context) {
   ImGui::SetNextItemWidth(-FLT_MIN);
   const bool isChanged = ImGui::InputTextWithHint("##Search", PKZL_ICON_MAGNIFYING_GLASS " Search", &m_Search, ImGuiInputTextFlags_EscapeClearsAll);
   ImGui::SetItemTooltip("Show only the entities with this in their name, and what they are under. Esc clears it.");
   if (m_Search.empty()) {
      m_SearchResult.reset();
      if (isChanged) {
         // The active entity may be one the search was hiding, or be far from what it was showing.
         m_KnownActive = {};
      }
      return;
   }

   m_SearchResult = SearchHierarchy(context.scene, m_Search);
   const std::ptrdiff_t hiddenCount = std::ranges::count_if(context.selection.GetEntities(), [this](const Entity entity) {
      return !IsShown(entity);
   });
   const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
   if (m_SearchResult->matches.empty()) {
      ImGui::TextWrapped("No entity has \"%s\" in its name.", m_Search.c_str());
   }
   if (hiddenCount > 0) {
      ImGui::TextWrapped("%s", std::format("{} selected {} hidden by the search.", hiddenCount, hiddenCount == 1 ? "entity is" : "entities are").c_str());
   }
}


bool
HierarchyPanel::IsShown(const Entity entity) const {
   return !m_SearchResult || m_SearchResult->shown.contains(entity);
}


void
HierarchyPanel::DrawTree(EditorContext& context) {
   m_Rows.clear();
   m_RangeTarget = {};
   {
      // ImGui remembers which nodes are open by their IDs. Nodes found by a search have IDs of their own,
      // so opening them to show what is below leaves the tree as it was once the search is cleared.
      const ScopedId searchId(m_Search.c_str());
      context.scene.ForEachRoot([&](const Entity root) {
         if (IsShown(root)) {
            DrawEntity(context, root);
         }
      });
   }
   if (!m_RangeTarget.IsNull()) {
      context.selection.SetRange(m_Rows, m_RangeAnchor, m_RangeTarget);
   }
   if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      m_PressedEntity = {};
   }

   // Clicking empty space clears the selection, unless it is being added to: a Ctrl+click that
   // just misses a row should not undo the ones before it.
   const ImGuiIO& io = ImGui::GetIO();
   if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::IsAnyItemHovered() && !io.KeyCtrl && !io.KeyShift) {
      context.selection.Clear();
   }

   // Right-clicking empty space offers to create a root entity, except in a prefab, which keeps
   // its one root (see IsPrefabRoot), and to paste. Pasting goes beside the active entity, so with
   // nothing selected it goes to the top, which is what empty space stands for.
   if (ImGui::BeginPopupContextWindow("HierarchyContext", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems)) {
      if (!context.isPrefab) {
         if (ImGui::MenuItem(PKZL_ICON_PLUS_SQUARE " Create Entity")) {
            m_PendingEdit = {.kind = PendingEdit::Kind::Create};
         }
         DrawCreatePrimitiveMenu("Create Primitive", {});
         ImGui::Separator();
      }
      if (DrawEntityCommandItem(context, EntityCommand::Paste)) {
         context.selection.Clear();
         context.entityCommand = EntityCommand::Paste;
      }
      ImGui::EndPopup();
   }

   // The whole window is a drop target that makes the dropped entity the last root (refused in a
   // prefab). Where targets overlap, ImGui gives the drop to the smallest, so an entity's own
   // node takes precedence over this one.
   ImGuiWindow* window = ImGui::GetCurrentWindow();
   if (ImGui::BeginDragDropTargetCustom(window->InnerRect, window->ID)) {
      if (const Entity dropped = AcceptEntityDrop(context, {}); !dropped.IsNull()) {
         m_PendingEdit = {.kind = PendingEdit::Kind::Move, .entity = dropped};
      }
      // A model or prefab dragged from the asset browser is added as a root, or under a prefab's
      // root.
      if (const std::optional<AssetId> asset = AcceptAssetDrop(context.assetDatabase, SceneAssetTypes)) {
         m_PendingEdit = {.kind = IsPrefab(context, *asset) ? PendingEdit::Kind::AddPrefab : PendingEdit::Kind::AddModel, .parent = GetTopLevelParent(context), .model = *asset};
      }
      ImGui::EndDragDropTarget();
   }
}


void
HierarchyPanel::DrawEntity(EditorContext& context, const Entity entity) {
   const Scene& scene = context.scene;
   Entity firstShownChild;
   scene.ForEachChild(entity, [&](const Entity child) {
      if (firstShownChild.IsNull() && IsShown(child)) {
         firstShownChild = child;
      }
   });

   ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanFullWidth | ImGuiTreeNodeFlags_DrawLinesToNodes | ImGuiTreeNodeFlags_FramePadding;
   if (firstShownChild.IsNull()) {
      flags |= ImGuiTreeNodeFlags_Leaf;
   }
   if (m_SearchResult) {
      flags |= ImGuiTreeNodeFlags_DefaultOpen;
   }
   const bool isActive = entity == context.selection.GetActive();
   const bool isSelected = context.selection.Contains(entity);
   if (isSelected) {
      flags |= ImGuiTreeNodeFlags_Selected;
   }
   m_Rows.push_back(entity);
   // ImGui remembers each node's open state, so an ancestor opened here stays open.
   if (std::ranges::contains(m_AncestorsToOpen, entity)) {
      ImGui::SetNextItemOpen(true);
   }

   // The entity's handle is its ID within the tree, so a node stays open when it is renamed.
   const ScopedId id(static_cast<int>(entity.GetHandle()));
   // Unnamed entities are greyed out, as the placeholder is in the properties panel.
   const Name* name = scene.TryGet<Name>(entity);
   const bool isNamed = name != nullptr && !name->Value.empty();
   const float rowX = ImGui::GetCursorScreenPos().x;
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
      // to an instance are not: they are the instance's own. While searching, ancestors shown only for
      // what is below them are greyed out.
      const bool isFound = !m_SearchResult || m_SearchResult->matches.contains(entity);
      const ImVec4 textColor = !isNamed || !isFound ? Theme::TextDisabled : (scene.Has<PrefabSource>(entity) ? Theme::BrandIndigoLight : Theme::Text);
      const ScopedColor color(ImGuiCol_Text, textColor);
      ImVec4 highlight = ImGui::GetStyleColorVec4(ImGuiCol_Header);
      if (isSelected && !isActive) {
         highlight.w *= 0.5f;
      }
      const ScopedColor header(ImGuiCol_Header, highlight);
      isOpen = ImGui::TreeNodeEx("##Entity", flags, "%s", isNamed ? name->Value.c_str() : UnnamedEntityLabel);
   }
   HandleEntityClick(context, entity);
   DrawEntityContextMenu(context, entity);
   DrawEntityDragAndDrop(context, entity, isOpen ? firstShownChild : Entity(), rowX);
   // Scrolls only if the node is out of view, and then centres it, so there is context
   // around it. The scroll takes effect next frame, when the window is laid out again.
   if (m_IsScrollToSelectionPending && entity == context.selection.GetActive()) {
      ImGui::ScrollToItem(ImGuiScrollFlags_KeepVisibleCenterY);
      m_IsScrollToSelectionPending = false;
   }

   if (isOpen) {
      scene.ForEachChild(entity, [&](const Entity child) {
         if (IsShown(child)) {
            DrawEntity(context, child);
         }
      });
      ImGui::TreePop();
   }
}


void
HierarchyPanel::HandleEntityClick(EditorContext& context, const Entity entity) {
   EntitySelection& selection = context.selection;
   // Right-clicking selects too, so the context menu acts on what is selected: the whole selection
   // if the entity is part of it, with the entity as the active one, else the entity alone.
   if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
      if (selection.Contains(entity)) {
         selection.SetActive(entity);
      } else {
         selection.Set(entity);
      }
      m_RangeAnchor = entity;
      return;
   }

   const ImGuiIO& io = ImGui::GetIO();
   if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) {
      if (io.KeyShift) {
         m_RangeTarget = entity;
         return;
      }
      m_RangeAnchor = entity;
      if (io.KeyCtrl) {
         selection.Toggle(entity);
      } else if (selection.Contains(entity) && selection.GetEntities().size() > 1) {
         m_PressedEntity = entity;
      } else {
         selection.Set(entity);
      }
      return;
   }

   const bool isDrag = io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] >= io.MouseDragThreshold * io.MouseDragThreshold;
   if (m_PressedEntity == entity && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && ImGui::IsItemHovered() && !isDrag) {
      selection.Set(entity);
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
         context.selection.Set(instanceRoot);
      }
      if (ImGui::MenuItem(PKZL_ICON_PENCIL_SIMPLE " Open Prefab")) {
         context.prefabRequest = {.kind = PrefabRequest::Kind::Open, .entity = instanceRoot};
      }
   }
   if (!context.isPrefab) {
      const bool isOnlySelected = context.selection.GetEntities().size() <= 1;
      if (ImGui::MenuItem(PKZL_ICON_PACKAGE " Create Prefab", nullptr, false, isOnlySelected)) {
         context.prefabRequest = {.kind = PrefabRequest::Kind::Create, .entity = entity};
      }
      ImGui::SetItemTooltip("%s", isOnlySelected ? "Saves the entity and its descendants as a prefab in Assets/Prefabs, and makes them an instance of it" : "A prefab has exactly one root entity. To make one from several, put them under one entity first.");
   }
   ImGui::Separator();
   if (ImGui::MenuItem(PKZL_ICON_PLUS_SQUARE " Create Child Entity")) {
      m_PendingEdit = {.kind = PendingEdit::Kind::Create, .parent = entity};
   }
   DrawCreatePrimitiveMenu("Create Child Primitive", entity);
   ImGui::Separator();
   if (const EntityCommand command = DrawEntityCommandItems(context); command != EntityCommand::None) {
      context.entityCommand = command;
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
// dropped entity its child, or puts it before or after the node (see GetDropPlace).
void
HierarchyPanel::DrawEntityDragAndDrop(const EditorContext& context, const Entity entity, const Entity firstShownChild, const float rowX) {
   const Scene& scene = context.scene;
   if (ImGui::BeginDragDropSource()) {
      const Id id = scene.Get<Id>(entity);
      ImGui::SetDragDropPayload(EntityPayloadType, &id, sizeof(id));
      ImGui::TextUnformatted(GetEntitiesLabel(scene, GetDraggedEntities(context, entity)).c_str());
      ImGui::EndDragDropSource();
   }
   if (ImGui::BeginDragDropTarget()) {
      const DropPlace place = GetDropPlace(context, entity, firstShownChild, rowX);
      if (const Entity dropped = AcceptEntityDrop(context, place); !dropped.IsNull()) {
         m_PendingEdit = {.kind = PendingEdit::Kind::Move, .entity = dropped, .parent = place.parent, .nextSibling = place.nextSibling};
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
   if (edit.kind != PendingEdit::Kind::None && edit.kind != PendingEdit::Kind::Move) {
      // What is about to be added is unlikely to match the search, and should be seen.
      m_Search.clear();
   }
   switch (edit.kind) {
      case PendingEdit::Kind::None:
         break;
      case PendingEdit::Kind::Create:
         CreateEntity(context, edit.parent);
         break;
      case PendingEdit::Kind::CreatePrimitive:
         CreatePrimitive(context, edit.shape, edit.parent);
         break;
      case PendingEdit::Kind::Move:
         MoveEntities(context, GetDraggedEntities(context, edit.entity), edit.parent, edit.nextSibling);
         if (!context.selection.Contains(edit.entity)) {
            context.selection.Set(edit.entity);
         }
         break;
      case PendingEdit::Kind::AddModel:
         InstantiateModelAsset(context, edit.model, edit.parent);
         // The focus is still in the asset browser, where the drag began. As in the viewport, it
         // follows what was dropped, so that the entity shortcuts act on it.
         ImGui::SetWindowFocus();
         break;
      case PendingEdit::Kind::AddPrefab:
         InstantiatePrefabAsset(context, edit.model, edit.parent);
         ImGui::SetWindowFocus();
         break;
   }
}

}
