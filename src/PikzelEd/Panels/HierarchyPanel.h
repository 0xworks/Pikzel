#pragma once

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
class HierarchyPanel final : public Panel {
public:
   HierarchyPanel();

protected:
   void OnImGui(EditorContext& context) override;

private:
   void DrawEntity(EditorContext& context, Entity entity);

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
