#pragma once

#include "Pikzel/Physics/CollisionLayers.h"

#include <box3d/types.h>

#include <cstdint>

// How collision layers (Physics/CollisionLayers.h) become Box3D's filter bits. Internal to
// src/Pikzel/Physics.
//
// Box3D gives every shape a filter of two 64-bit words: categoryBits, what the shape is, and
// maskBits, what it accepts. Two shapes collide only if each accepts what the other is:
//
//    (a.maskBits & b.categoryBits) != 0 && (a.categoryBits & b.maskBits) != 0
//
// A query has a filter too, and hits a shape by the same test. Sensors use it to decide what
// they notice.
//
// The bits are laid out as:
//
//    bits 0 to 31   one per layer: a solid shape's category is its layer's bit
//    bit 63         SensorCategory: the category of every sensor
//
// A solid shape on layer L is (category = bit L, mask = the layers L collides with, plus
// SensorCategory). A sensor on layer S is (category = SensorCategory, mask = the layers S collides
// with). Working through the test:
//
//  - Two solid shapes collide if their layers do. The matrix is symmetric, so the two halves of
//    the test agree.
//  - A sensor notices a solid shape if their layers collide: the solid shape accepts every
//    sensor, and the sensor accepts the shape's layer.
//  - A sensor never notices another sensor: neither accepts SensorCategory.
//  - Queries never hit sensors. A query's mask is a mask of layers, in the low 32 bits, and no
//    sensor's category is there. Without this, Box3D's queries (which do not skip sensors of
//    their own accord) would have a ray stop at a trigger volume, and a kinematic character walk
//    into one as if it were a wall.
//
// A character's sensor visitor (see MakeSensorVisitorFilter) is a shape that only sensors see:
// (category = bit L, mask = SensorCategory). It collides with no solid shape, which does not have
// SensorCategory as its category; a sensor accepting layer L notices it; and no query hits it,
// because no query's category has SensorCategory in it.
//
// Giving sensors one shared category, rather than a second bit per layer, is what leaves room
// for 32 layers in 64 bits, and the layer test still happens, on the sensor's mask.
namespace Pikzel {

inline constexpr uint64_t SensorCategory = uint64_t{1} << 63;


inline b3Filter
MakeShapeFilter(const CollisionLayers& layers, const uint32_t layer, const bool isSensor) {
   b3Filter filter = b3DefaultFilter();
   const uint64_t collidesWith = layers.GetCollisionMask(layer);
   if (isSensor) {
      filter.categoryBits = SensorCategory;
      filter.maskBits = collidesWith;
   } else {
      filter.categoryBits = LayerMask(layers.Resolve(layer));
      filter.maskBits = collidesWith | SensorCategory;
   }
   return filter;
}


// The filter of a shape that sensors notice and nothing else does: a character's sensor visitor,
// which reaches down to its feet where its capsule does not (see "Sensors at floor level" in
// docs/Physics.md). It is on the same layer as solidFilter, the character's capsule, so sensors
// treat it as they would the capsule, but accepts only sensors, so it collides with nothing.
inline b3Filter
MakeSensorVisitorFilter(const b3Filter& solidFilter) {
   b3Filter filter = solidFilter;
   filter.maskBits = SensorCategory;
   return filter;
}

// A query that hits solid shapes on the layers in layerMask. Its category has every bit set but
// SensorCategory, so that it is accepted by every solid shape, whatever that shape's layer collides
// with (a query for Debris finds debris, even though debris collides with nothing on the query's
// side), but not by a sensor visitor, which accepts nothing else.
inline b3QueryFilter
MakeQueryFilter(const uint32_t layerMask) {
   b3QueryFilter filter = b3DefaultQueryFilter();
   filter.categoryBits = ~SensorCategory;
   filter.maskBits = layerMask;
   return filter;
}


// The queries that move a kinematic character, or find the ground under any character: they
// hit what a solid shape on the character's layer would collide with, as if the query were that
// shape.
inline b3QueryFilter
MakeCharacterQueryFilter(const CollisionLayers& layers, const uint32_t layer) {
   b3QueryFilter filter = b3DefaultQueryFilter();
   filter.categoryBits = LayerMask(layers.Resolve(layer));
   filter.maskBits = layers.GetCollisionMask(layer);
   return filter;
}


// The overlap query that finds the sensors a kinematic character is inside, which has no shape
// for Box3D's sensors to notice. It finds only sensors, and only those that accept the
// character's layer.
inline b3QueryFilter
MakeSensorQueryFilter(const CollisionLayers& layers, const uint32_t layer) {
   b3QueryFilter filter = b3DefaultQueryFilter();
   filter.categoryBits = LayerMask(layers.Resolve(layer));
   filter.maskBits = SensorCategory;
   return filter;
}

}
