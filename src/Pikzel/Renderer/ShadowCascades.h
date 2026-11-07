#pragma once

#include <rtm/types.h>
#include <rtm/vector4f.h>

#include <cstdint>
#include <vector>

// Cascaded shadow maps for a directional light: the CPU side, which decides what each
// cascade covers. Nothing here touches the GPU, so it can be tested on its own.
//
// Why cascades
// ------------
// A directional light's shadow map is an orthographic view of the scene from the light. One
// map stretched over everything the camera can see spreads its texels evenly over the
// whole view. But the camera sees nearby surfaces large and distant ones small: near the
// camera a texel covers many pixels and shadows turn blocky, while far away many texels
// fall into one pixel and are wasted. The resolution the view needs grows with closeness.
//
// Cascaded shadow maps (also called parallel-split shadow maps; Zhang et al. 2006, Dimitrov
// 2007) split the camera's view into ranges of distance, the cascades, and give each its
// own map. The ranges grow with distance, so the nearest cascade covers a small region
// with fine texels and the farthest a large one with coarse texels. While shading, each
// point is looked up in the cascade for its distance.
//
// Choosing the splits
// -------------------
// The ideal split, for texels that look the same size on screen at every distance, is
// logarithmic: each cascade ends a fixed factor further away than it starts. With a near
// plane very close to the camera, though, that gives the first cascades slivers of space
// that are often empty. A uniform split wastes resolution close up. The "practical" split
// scheme blends the two (ComputeCascadeSplits).
//
// Fitting a cascade
// -----------------
// Each cascade's map must cover its slice of the camera's view frustum. FitShadowCascade
// fits it around the slice's bounding sphere rather than tightly around the slice: a
// sphere looks the same from every direction, so the map's size does not change as the
// camera turns. Together with snapping the map to whole texels as the camera moves, that
// keeps shadow edges from shimmering, at the cost of some unused texels at the corners.
//
// Culling casters
// ---------------
// Every cascade is a separate rendering pass, so without culling every caster is drawn
// once per cascade. A directional light's rays are parallel, so an object outside a
// cascade's box, across the light's view, can never cast a shadow inside it: its shadow
// falls straight down the light's direction, outside the box too. Nor can an object
// beyond the box's far end, which is further from the light than everything the cascade
// shades. IsSphereInShadowCascade tests for both, which makes skipping such objects exact:
// no shadow goes missing. The near cascades cover small areas, so most objects are skipped
// from all but the farthest.
namespace Pikzel {

// Splits the view distances from nearDistance to farDistance into cascadeCount ranges.
// Returns cascadeCount + 1 distances: the first is nearDistance, the last farDistance, and
// cascade i covers [splits[i], splits[i + 1]].
//
// logarithmicWeight blends between a uniform split (0) and a logarithmic one (1), as in
// Zhang et al.'s practical split scheme. Values around 0.75 suit most views.
std::vector<float> ComputeCascadeSplits(float nearDistance, float farDistance, uint32_t cascadeCount, float logarithmicWeight);

// The smallest sphere that encloses a slice of a perspective view frustum: the part between
// nearDistance and farDistance in front of the camera. Its centre is on the view axis,
// distance in front of the camera.
struct FrustumSliceSphere {
   float distance = 0.0f;
   float radius = 0.0f;
};

FrustumSliceSphere ComputeFrustumSliceSphere(float verticalFov, float aspectRatio, float nearDistance, float farDistance);

struct ShadowCascadeSettings {
   // The camera whose view the cascade covers: its position, unit forward direction,
   // vertical field of view (radians) and aspect ratio (width / height).
   rtm::vector4f cameraPosition = rtm::vector_zero();
   rtm::vector4f cameraForward = rtm::vector_set(0.0f, 0.0f, -1.0f);
   float verticalFov = 1.0f;
   float aspectRatio = 1.0f;

   // The slice of the camera's view this cascade covers, as distances along cameraForward.
   float nearDistance = 0.1f;
   float farDistance = 10.0f;

   // The unit direction the light travels in.
   rtm::vector4f lightDirection = rtm::vector_set(0.0f, -1.0f, 0.0f);

   // A sphere that encloses everything that can cast a shadow. Casters can lie outside the
   // slice, between it and the light, so the map's depth range reaches back to include
   // them.
   rtm::vector4f casterCenter = rtm::vector_zero();
   float casterRadius = 1.0f;

   // The shadow map's width and height in texels.
   uint32_t mapSize = 2048;
};

struct ShadowCascade {
   // Takes world space to the cascade's clip space (reversed-Z, as everywhere in the engine):
   // the map covers x and y from -1 to +1, and depth runs from 1 nearest the light to 0.
   rtm::matrix4x4f viewProjection;
   // The width of one shadow map texel, in world units.
   float texelSize = 0.0f;
   // Half the width (and height) of the square the map covers, in world units.
   float halfSize = 0.0f;
   // How deep the box is along the light's direction, in world units: depth 1 to 0 in clip
   // space spans this distance.
   float depthRange = 0.0f;
};

// Fits a cascade's orthographic shadow map around a slice of the camera's view. See
// "Fitting a cascade" above.
ShadowCascade FitShadowCascade(const ShadowCascadeSettings& settings);

// Whether a sphere, typically the bounds of something that casts shadows, overlaps the
// cascade's box, and so may cast a shadow into it. See "Culling casters" above. The test is
// conservative: a sphere near a corner of the box can pass without touching it.
bool IsSphereInShadowCascade(const ShadowCascade& cascade, rtm::vector4f center, float radius);

}
