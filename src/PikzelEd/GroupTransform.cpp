#include "PikzelEd/GroupTransform.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>
#include <rtm/scalarf.h>
#include <rtm/vector4f.h>

namespace Pikzel {

namespace {

// Scales closer to zero than this cannot be divided by to find how much a drag has scaled them.
constexpr float s_MinScale = 1e-6f;


// How many times larger scale is than start. An axis that started at zero, which no factor can
// bring back, counts as unscaled.
float
GetScaleFactor(const float scale, const float start) {
   return rtm::scalar_abs(start) > s_MinScale ? scale / start : 1.0f;
}

}


void
GroupTransform::Begin(const Scene& scene, const std::span<const Entity> entities, const Entity pivot) {
   m_Members.clear();
   for (const Entity entity : entities) {
      m_Members.push_back({.entity = entity, .world = scene.ComputeWorldTransform(entity)});
   }
   m_Pivot = pivot;
   m_PivotStart = scene.ComputeWorldTransform(pivot);
}


const Transform&
GroupTransform::GetPivotStart() const {
   return m_PivotStart;
}


// The frame the entities are carried by starts at the pivot with a scale of 1, and ends with how
// much the pivot has been scaled since. Using the pivot's own scale would give the same result, but
// not when that is zero on some axis.
void
GroupTransform::Apply(Scene& scene, const Transform& pivot) const {
   const Transform before = {.Translation = m_PivotStart.Translation, .Rotation = m_PivotStart.Rotation};
   const Transform after = {
      .Translation = pivot.Translation,
      .Rotation = pivot.Rotation,
      .Scale = rtm::vector_set(GetScaleFactor(rtm::vector_get_x(pivot.Scale), rtm::vector_get_x(m_PivotStart.Scale)), GetScaleFactor(rtm::vector_get_y(pivot.Scale), rtm::vector_get_y(m_PivotStart.Scale)), GetScaleFactor(rtm::vector_get_z(pivot.Scale), rtm::vector_get_z(m_PivotStart.Scale)), 0.0f),
   };
   const bool isTurned = !rtm::vector_all_equal(rtm::quat_to_vector(pivot.Rotation), rtm::quat_to_vector(m_PivotStart.Rotation));
   const bool isScaled = !rtm::vector_all_equal3(pivot.Scale, m_PivotStart.Scale);
   for (const Member& member : m_Members) {
      const Transform world = CombineTransforms(RelativeTransform(member.world, before, member.world), after);
      Transform& local = scene.Get<Transform>(member.entity);
      const Transform newLocal = RelativeTransform(world, scene.ComputeParentWorldTransform(member.entity), local);
      // Turning or scaling the pivot leaves it where it is.
      if (member.entity != m_Pivot || (!isTurned && !isScaled)) {
         local.Translation = newLocal.Translation;
      }
      if (isTurned) {
         local.Rotation = newLocal.Rotation;
      }
      if (isScaled) {
         local.Scale = newLocal.Scale;
      }
   }
}

}
