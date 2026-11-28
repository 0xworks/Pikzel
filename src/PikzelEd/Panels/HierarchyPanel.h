#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/PrimitiveMeshes.h"
#include "PikzelEd/Panels/Panel.h"

#include <vector>

namespace Pikzel {

// Shows the scene's entities as a tree that follows their parent-child hierarchy, and selects
// the entity clicked on.
//
// When the selection is changed by something else (picking in the viewport, importing a
// model), the panel reveals the selected entity: it opens the entity's ancestors and scrolls
// the tree so the entity can be seen. A selection made by clicking in the panel is already in
// view, so it is left alone, and the panel does not jump while it is being used.
//
// The tree also edits the hierarchy (see EntityEdits.h):
//  - right-clicking an entity offers to create a child of it (empty, or a primitive shape) or
//    delete it, and right-clicking empty space offers to create a root entity or primitive;
//  - dragging an entity onto another makes it that entity's last child, and dragging it onto
//    empty space makes it a root;
//  - an entity's menu makes a prefab of it, and an instance's entities are drawn in another
//    color, with their menus offering to open the prefab (see Scene/Prefab.h).
// Siblings cannot be reordered by dragging, because the scene keeps no sibling order of its
// own yet: an entity moved to a new parent always becomes its last child.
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
         Duplicate,
         Delete,
         Reparent,
         AddModel,
         AddPrefab,
      };
      Kind kind = Kind::None;
      // The entity to duplicate, delete or move. Unused for Create.
      Entity entity;
      // The parent to create under or move to. Null for a root.
      Entity parent;
      // The model or prefab asset to add, for AddModel and AddPrefab.
      AssetId model;
      // The shape to create, for CreatePrimitive.
      PrimitiveShape shape = PrimitiveShape::Box;
   };

   // Draws a menu of the primitive shapes, which creates the one chosen under parent.
   void DrawCreatePrimitiveMenu(const char* label, Entity parent);

   void DrawEntity(EditorContext& context, Entity entity);
   void DrawEntityContextMenu(EditorContext& context, Entity entity);
   void DrawEntityDragAndDrop(const EditorContext& context, Entity entity);
   void ApplyPendingEdit(EditorContext& context);

   PendingEdit m_PendingEdit;

   // The selection as of the end of the last frame the panel was drawn, to notice when
   // something else changes it. Checked when the panel is next drawn, so a selection made
   // while the panel was closed is revealed when it reopens.
   Entity m_KnownSelection;
   // While revealing the selection this frame: its ancestors, to be opened, and whether the
   // tree still needs scrolling to it.
   std::vector<Entity> m_AncestorsToOpen;
   bool m_IsScrollToSelectionPending = false;
};

}
