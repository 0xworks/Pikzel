#include "Pikzel/Physics/CharacterGround.h"

#include <box3d/box3d.h>

#include <cfloat>
#include <cmath>
#include <numbers>

namespace Pikzel {

namespace {

constexpr int s_SkirtCount = 8;


struct CastContext {
   b3BodyId ignored;
   CharacterGround ground;
};


float FindClosest(const b3ShapeId shape, const b3Pos point, const b3Vec3 normal, const float fraction, uint64_t, int, int, void* context) {
   CastContext& cast = *static_cast<CastContext*>(context);
   const b3BodyId body = b3Shape_GetBody(shape);
   if (B3_ID_EQUALS(body, cast.ignored)) {
      return -1.0f;
   }
   cast.ground.isHit = true;
   cast.ground.point = point;
   cast.ground.normal = normal;
   cast.ground.body = body;
   cast.ground.fraction = fraction;
   // Clip the ray here: only closer hits are wanted from now on.
   return fraction;
}


CharacterGround CastDown(const b3WorldId world, const b3Pos origin, const b3Vec3 offset, const float reach, const float minGroundNormalY, const b3QueryFilter& filter, const b3BodyId ignored) {
   CastContext cast{.ignored = ignored};
   cast.ground.origin = b3OffsetPos(origin, offset);
   cast.ground.offset = offset;
   b3World_CastRay(world, cast.ground.origin, {0.0f, -reach, 0.0f}, filter, FindClosest, &cast);
   cast.ground.isWalkable = cast.ground.isHit && cast.ground.normal.y >= minGroundNormalY;
   return cast.ground;
}

}


CharacterGround FindCharacterGround(const b3WorldId world, const b3Pos origin, const float reach, const float restLength, const float radius, const b3Vec3 heading, const float minGroundNormalY, const b3QueryFilter filter, const b3BodyId ignored) {
   CharacterGround ground = CastDown(world, origin, {0.0f, 0.0f, 0.0f}, reach, minGroundNormalY, filter, ignored);
   if (ground.isWalkable) {
      return ground;
   }

   b3Vec3 forward{heading.x, 0.0f, heading.z};
   forward = b3LengthSquared(forward) > FLT_EPSILON ? b3Normalize(forward) : b3Vec3{1.0f, 0.0f, 0.0f};
   const b3Vec3 side{-forward.z, 0.0f, forward.x};

   float leastDisplacement = FLT_MAX;
   for (int i = 0; i < s_SkirtCount; ++i) {
      const float angle = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(s_SkirtCount);
      const b3Vec3 offset = b3MulSV(radius, b3Add(b3MulSV(std::cos(angle), forward), b3MulSV(std::sin(angle), side)));
      const CharacterGround hit = CastDown(world, origin, offset, reach, minGroundNormalY, filter, ignored);
      if (!hit.isWalkable) {
         continue;
      }
      const float displacement = std::abs(hit.fraction * reach - restLength);
      if (displacement < leastDisplacement) {
         leastDisplacement = displacement;
         ground = hit;
      }
   }
   return ground;
}

}
