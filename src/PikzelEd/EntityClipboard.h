#pragma once

#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/EntitySnapshot.h"

#include <vector>

namespace Pikzel {

// The entities last cut or copied, for pasting (see CopyEntities and PasteEntities in
// EntityEdits.h).
//
// The editor has one, which its documents share (see EditorServices), so entities can be copied
// from the scene and pasted into another opened later, or into the prefab open beside it. It holds
// snapshots, which refer to nothing in the scene they came from, so the originals can be changed or
// deleted, and their scene closed. It is not the system's clipboard: entities cannot be pasted into
// another program, nor into another editor, whose project would not have their assets.
struct EntityClipboard {
   // An entity and its descendants.
   struct Subtree {
      // In CaptureSubtree's order. Any prefab instance's overrides are as they were when it was
      // copied.
      std::vector<EntitySnapshot> snapshots;
      // Where its parent was in the world, or the identity for a root: with the entity's Transform,
      // where the entity was.
      Transform parentWorld;
      // Whether it was the active entity, whose copy is active once pasted.
      bool isActive = false;
   };
   // In hierarchy order. Empty if nothing has been copied yet.
   std::vector<Subtree> subtrees;
};

}
