#pragma once

#include "PikzelEd/Panels/Panel.h"

namespace Pikzel {

// Shows the scene's entities as a tree that follows their parent-child hierarchy, and selects
// the entity clicked on.
class HierarchyPanel final : public Panel {
public:
   HierarchyPanel();

protected:
   void OnImGui(EditorContext& context) override;

private:
   void DrawEntity(EditorContext& context, Entity entity);
};

}
