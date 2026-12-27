#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/PrimitiveMeshes.h"
#include "PikzelEd/HierarchySearch.h"
#include "PikzelEd/Panels/Panel.h"

#include <optional>
#include <string>
#include <vector>

namespace Pikzel {

// Shows the scene's entities as a tree that follows their parent-child hierarchy, and selects
// the entity clicked on. Ctrl+click adds an entity to the selection or takes it out, and
// Shift+click selects every row from the last entity clicked without Shift to this one, as in
// lists generally. The active entity (see EntitySelection) is highlighted more strongly than the
// others.
//
// When the selection is changed by something else (picking in the viewport, importing a
// model), the panel reveals the active entity: it opens the entity's ancestors and scrolls
// the tree so the entity can be seen. A selection made by clicking in the panel is already in
// view, so it is left alone, and the panel does not jump while it is being used.
//
// Typing in the search box shows only the entities whose names contain what is typed, with their
// ancestors (see HierarchySearch.h). Everything else works on the rows shown as it does on the whole
// tree. What is selected stays selected when a search hides it, as it does when its parent is closed, and
// the panel says so, since deleting, say, acts on it too. Clearing the search reveals the active entity.
//
// The tree also edits the hierarchy (see EntityEdits.h):
//  - right-clicking an entity offers to create a child of it (empty, or a primitive shape), and
//    the commands that act on the whole selection (see EntityCommands.h); right-clicking empty
//    space offers to create a root entity or primitive, or to paste at the top;
//  - dragging an entity onto another makes it that entity's last child, dragging it between two rows
//    puts it there, which a line shows, and dragging it onto empty space makes it the last root.
//    Dragging one of several selected entities moves them all;
//  - an entity's menu makes a prefab of it, and an instance's entities are drawn in another
//    color, with their menus offering to open the prefab (see Scene/Prefab.h).
class HierarchyPanel final : public Panel {
public:
   HierarchyPanel();

protected:
   void OnImGui(EditorContext& context) override;

private:
   // An edit asked for while the tree was being drawn. The tree is drawn from inside
   // Scene::ForEachChild, which must not see the hierarchy change, so the edit is made once
   // the tree is finished.
   struct PendingEdit {
      enum class Kind {
         None,
         Create,
         CreatePrimitive,
         Move,
         AddModel,
         AddPrefab,
      };
      Kind kind = Kind::None;
      // The entity to move, for Move, with the rest of the selection if it is selected.
      Entity entity;
      // The parent to create under or move to. Null for a root.
      Entity parent;
      // The sibling to move before, for Move. Null to move to the end.
      Entity nextSibling;
      // The model or prefab asset to add, for AddModel and AddPrefab.
      AssetId model;
      // The shape to create, for CreatePrimitive.
      PrimitiveShape shape = PrimitiveShape::Box;
   };

   // Draws a menu of the primitive shapes, which creates the one chosen under parent.
   void DrawCreatePrimitiveMenu(const char* label, Entity parent);

   // The box to search in, and how much of the selection the search hides.
   void DrawSearch(const EditorContext& context);
   // The tree, and what clicking, dragging and dropping in the space around it does.
   void DrawTree(EditorContext& context);
   // Whether entity has a row, if its ancestors are open: always, unless a search hides it.
   bool IsShown(Entity entity) const;
   void DrawEntity(EditorContext& context, Entity entity);
   // Selects the entity whose row was just drawn, if it was clicked.
   void HandleEntityClick(EditorContext& context, Entity entity);
   void DrawEntityContextMenu(EditorContext& context, Entity entity);
   // firstShownChild is the first of the entity's children to have a row, if its node is open, and rowX
   // where the entity's own row starts, indented.
   void DrawEntityDragAndDrop(const EditorContext& context, Entity entity, Entity firstShownChild, float rowX);
   void ApplyPendingEdit(EditorContext& context);

   PendingEdit m_PendingEdit;

   // What is typed into the search box, and what it found this frame, if it is not empty.
   std::string m_Search;
   std::optional<HierarchySearchResult> m_SearchResult;

   // The active entity as of the end of the last frame the panel was drawn, to notice when
   // something else changes it. Checked when the panel is next drawn, so a selection made
   // while the panel was closed is revealed when it reopens.
   Entity m_KnownActive;
   // The entities whose rows have been drawn this frame, from the top: all but those under a closed
   // node. A Shift+click selects from these.
   std::vector<Entity> m_Rows;
   // Where a Shift+click selects from: the last entity clicked without Shift, or made active by
   // something else.
   Entity m_RangeAnchor;
   // The entity Shift+clicked this frame. The range is selected once every row has been drawn, since
   // it may reach below the one clicked.
   Entity m_RangeTarget;
   // An entity pressed that was one of several selected. Releasing it without dragging selects it
   // alone; doing so at once would leave no way to drag them all.
   Entity m_PressedEntity;
   // While revealing the active entity this frame: its ancestors, to be opened, and whether the
   // tree still needs scrolling to it.
   std::vector<Entity> m_AncestorsToOpen;
   bool m_IsScrollToSelectionPending = false;
};

}
