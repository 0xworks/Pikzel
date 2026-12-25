#pragma once

#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Entity.h"

#include <span>
#include <vector>

namespace Pikzel {

class Scene;

// Moves, turns and scales several entities together around a pivot, as the transform gizmo does with
// a selection of more than one.
//
// The entities move as though, for the length of the drag, they were children of something at the
// pivot: each one's placement relative to the pivot when the drag began is worked out with
// RelativeTransform, and put back onto the pivot as it is now with CombineTransforms. That moves
// them alike, swings them around the pivot, and spreads them out from it, by the same rules a
// parent moves its children by. So, as with a parent, scaling along one axis scales each entity
// along its own axes, and never skews one that is turned relative to the pivot (see
// CombineTransforms).
//
// Every update starts from the placements the drag began with, rather than from the last update's.
// Rounding errors then do not add up over the hundreds of frames of a drag, and a group scaled down
// to nothing comes back when the mouse does.
class GroupTransform {
public:
   // Remembers where entities are, and pivot, the active entity, in the world. No entity may be the
   // ancestor of another (see GetTopmostEntities), or it would be moved twice. The pivot need not be
   // one of them: it may be a descendant of one, and move with it.
   void Begin(const Scene& scene, std::span<const Entity> entities, Entity pivot);

   // Where the pivot was at Begin, in the world.
   const Transform& GetPivotStart() const;

   // Places the entities for the pivot being at pivot, which must differ from where it started in
   // only its translation, rotation or scale. Writes only the parts of each entity's Transform that
   // such a change affects: the others would come back equal only up to rounding, and an entity
   // moved within a prefab instance would seem to have changed its scale.
   void Apply(Scene& scene, const Transform& pivot) const;

private:
   struct Member {
      Entity entity;
      // Its world transform at Begin.
      Transform world;
   };
   std::vector<Member> m_Members;
   Entity m_Pivot;
   Transform m_PivotStart;
};

}
