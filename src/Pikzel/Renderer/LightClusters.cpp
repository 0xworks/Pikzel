#include "Pikzel/Renderer/LightClusters.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Renderer/LightSelection.h"

#include <rtm/matrix4x4f.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace Pikzel {

namespace {

// The first slice, which starts at the camera, ends no nearer than this fraction of the furthest
// depth. Otherwise a light around the camera, whose reach starts at the near plane, would have most
// of the slices spent on the first few centimetres.
constexpr float s_MinSliceDepthFraction = 1.0f / 256.0f;

// How much further than it does a light is taken to reach, as a fraction of its own reach and of its
// distance from the camera. The shader finds a pixel's cluster with its own rounding, so a point on
// the boundary between two may be looked up in either. This is far more than the rounding, and far
// less than a cluster.
constexpr float s_ReachMargin = 2e-4f;

struct Interval {
   float min = 0.0f;
   float max = 0.0f;

   // How far a value is outside the interval, or 0 inside it.
   float GetDistance(const float value) const {
      return std::max({min - value, value - max, 0.0f});
   }
};

// A box around each cluster of one slice, in view space, with z the depth, so positive in front of
// the camera. Its sides are shared by whole columns and rows.
struct SliceBoxes {
   std::array<Interval, s_LightClusterColumnCount> x;
   std::array<Interval, s_LightClusterRowCount> y;
   Interval z;
};

// What a light reaches, in the same space: a sphere around it and, for a spot light, its cone.
struct ViewLight {
   std::array<float, 3> center = {};
   float radius = 0.0f;
   bool isSpot = false;
   std::array<float, 3> apex = {};
   std::array<float, 3> direction = {};
   float cosAngle = 0.0f;
   float sinAngle = 0.0f;
   float margin = 0.0f;
};

// One entry of one cluster's list, before the lists are sorted out.
struct ClusterLight {
   uint32_t cluster = 0;
   uint32_t light = 0;
};


// Turns a view-space vector's z, which is negative in front of the camera, into a depth.
std::array<float, 3>
ToDepthSpace(const rtm::vector4f viewSpace) {
   return {rtm::vector_get_x(viewSpace), rtm::vector_get_y(viewSpace), -static_cast<float>(rtm::vector_get_z(viewSpace))};
}


ViewLight
ToViewLight(const GpuLight& light, const rtm::matrix4x4f& viewMatrix) {
   const auto toViewSpace = [&](const rtm::vector4f v, const float w) {
      return ToDepthSpace(rtm::matrix_mul_vector(rtm::vector_set_w(v, w), viewMatrix));
   };
   const BoundingSphere sphere = GetLightBounds(light);
   ViewLight result = {.center = toViewSpace(sphere.center, 1.0f), .radius = sphere.radius, .isSpot = light.type == GpuLightType::Spot};
   result.margin = s_ReachMargin * (sphere.radius + std::hypot(result.center[0], result.center[1], result.center[2]));
   result.radius += result.margin;
   if (result.isSpot) {
      const float angle = GetSpotOuterAngle(light);
      result.apex = toViewSpace(rtm::vector_load3(light.position.data()), 1.0f);
      result.direction = toViewSpace(rtm::vector_load3(light.direction.data()), 0.0f);
      result.cosAngle = std::cos(angle);
      result.sinAngle = std::sin(angle);
   }
   return result;
}


// The range of a coordinate over one column or row of a slice: a tile's edges fan out from the
// camera, so at a depth d they are at edge * d. minEdge and maxEdge are the edges at depth 1.
Interval
GetSide(const float minEdge, const float maxEdge, const Interval& depth) {
   return {.min = minEdge * (minEdge < 0.0f ? depth.max : depth.min), .max = maxEdge * (maxEdge > 0.0f ? depth.max : depth.min)};
}


// The first slice is from the camera to firstDepth, and the rest divide what is from there to
// lastDepth.
std::vector<SliceBoxes>
MakeSliceBoxes(const LightClusterView& view, const float firstDepth, const float lastDepth) {
   // Half the image's size at depth 1.
   const float halfHeight = std::tan(view.verticalFov * 0.5f);
   const float halfWidth = halfHeight * view.aspectRatio;
   const auto getSliceEnd = [&](const uint32_t slice) {
      return firstDepth * std::pow(lastDepth / firstDepth, static_cast<float>(slice) / static_cast<float>(s_LightClusterSliceCount - 1));
   };
   std::vector<SliceBoxes> slices(s_LightClusterSliceCount);
   for (uint32_t slice = 0; slice < s_LightClusterSliceCount; ++slice) {
      SliceBoxes& boxes = slices[slice];
      boxes.z = {.min = slice == 0 ? 0.0f : getSliceEnd(slice - 1), .max = getSliceEnd(slice)};
      for (uint32_t column = 0; column < s_LightClusterColumnCount; ++column) {
         const auto getEdge = [&](const uint32_t i) {
            return halfWidth * (2.0f * static_cast<float>(i) / static_cast<float>(s_LightClusterColumnCount) - 1.0f);
         };
         boxes.x[column] = GetSide(getEdge(column), getEdge(column + 1), boxes.z);
      }
      for (uint32_t row = 0; row < s_LightClusterRowCount; ++row) {
         // Rows go down the image, and y up.
         const auto getEdge = [&](const uint32_t i) {
            return halfHeight * (1.0f - 2.0f * static_cast<float>(i) / static_cast<float>(s_LightClusterRowCount));
         };
         boxes.y[row] = GetSide(getEdge(row + 1), getEdge(row), boxes.z);
      }
   }
   return slices;
}


// Whether a spot light's cone, taken to go on for ever, comes within a sphere around the box. In
// the plane through the cone's axis and the sphere's centre, the centre is `along` the axis from the
// light and `across` from it, and the cone's side is a line through the light, so the centre's
// distance outside that line is
//
//    across * cos(angle) - along * sin(angle)
//
// Behind the light, the nearest point of the cone is its tip, which is further than the line, so
// the test may keep a box there that it need not. Most of those are beyond the light's own sphere.
bool
IsConeNearBox(const ViewLight& light, const Interval& x, const Interval& y, const Interval& z) {
   const std::array<float, 3> toCenter = {0.5f * (x.min + x.max) - light.apex[0], 0.5f * (y.min + y.max) - light.apex[1], 0.5f * (z.min + z.max) - light.apex[2]};
   const float radius = 0.5f * std::hypot(x.max - x.min, y.max - y.min, z.max - z.min);
   const float along = toCenter[0] * light.direction[0] + toCenter[1] * light.direction[1] + toCenter[2] * light.direction[2];
   const float distanceSquared = toCenter[0] * toCenter[0] + toCenter[1] * toCenter[1] + toCenter[2] * toCenter[2];
   const float across = std::sqrt(std::max(distanceSquared - along * along, 0.0f));
   return across * light.cosAngle - along * light.sinAngle <= radius + light.margin;
}


// Adds an entry for each cluster the light may reach.
//
// The squared distance from a point to a box is the sum of the squares of its distances outside the
// box along each axis. The boxes of a slice share their depths, those of a row their heights and
// those of a column their widths, so each axis is worked out once for all of them, and a slice or
// row already too far away is skipped whole.
void
ListClusters(const ViewLight& light, const uint32_t lightIndex, const std::vector<SliceBoxes>& slices, std::vector<ClusterLight>& entries) {
   const auto square = [](const float value) {
      return value * value;
   };
   const float radiusSquared = square(light.radius);
   for (uint32_t slice = 0; slice < s_LightClusterSliceCount; ++slice) {
      const SliceBoxes& boxes = slices[slice];
      const float sliceDistance = square(boxes.z.GetDistance(light.center[2]));
      if (sliceDistance > radiusSquared) {
         continue;
      }
      for (uint32_t row = 0; row < s_LightClusterRowCount; ++row) {
         const float rowDistance = sliceDistance + square(boxes.y[row].GetDistance(light.center[1]));
         if (rowDistance > radiusSquared) {
            continue;
         }
         for (uint32_t column = 0; column < s_LightClusterColumnCount; ++column) {
            const bool isReached = rowDistance + square(boxes.x[column].GetDistance(light.center[0])) <= radiusSquared;
            if (isReached && (!light.isSpot || IsConeNearBox(light, boxes.x[column], boxes.y[row], boxes.z))) {
               entries.push_back({.cluster = (slice * s_LightClusterRowCount + row) * s_LightClusterColumnCount + column, .light = lightIndex});
            }
         }
      }
   }
}

}


LightClusters
BuildLightClusters(const LightClusterView& view, const std::span<const GpuLight> lights, const std::size_t unboundedCount, const std::size_t maxIndexCount) {
   PKZL_CORE_ASSERT(view.nearDistance > 0.0f && view.aspectRatio > 0.0f, "The view must have a near plane and a size");
   LightClusters result;
   result.clusters.resize(s_LightClusterCount);
   if (lights.size() <= unboundedCount) {
      return result;
   }

   std::vector<ViewLight> viewLights;
   viewLights.reserve(lights.size() - unboundedCount);
   float nearest = std::numeric_limits<float>::max();
   float furthest = 2.0f * view.nearDistance;
   for (const GpuLight& light : lights.subspan(unboundedCount)) {
      PKZL_CORE_ASSERT(!IsUnboundedLight(light), "A light in the clusters must have a range");
      const ViewLight& viewLight = viewLights.emplace_back(ToViewLight(light, view.viewMatrix));
      nearest = std::min(nearest, viewLight.center[2] - viewLight.radius);
      furthest = std::max(furthest, viewLight.center[2] + viewLight.radius);
   }

   // The first slice ends a little short of the nearest light's reach: were they to touch, rounding
   // could put that light in the whole of it. The ends are at least a factor of two apart, so that the
   // slices are never so thin that rounding in the logarithm could matter.
   const float firstDepth = std::clamp(0.99f * nearest, std::max(view.nearDistance, furthest * s_MinSliceDepthFraction), furthest * 0.5f);
   result.sliceScale = static_cast<float>(s_LightClusterSliceCount - 1) / std::log2(furthest / firstDepth);
   result.sliceBias = 1.0f - std::log2(firstDepth) * result.sliceScale;
   const std::vector<SliceBoxes> slices = MakeSliceBoxes(view, firstDepth, furthest);

   std::vector<ClusterLight> entries;
   for (std::size_t i = 0; i < viewLights.size(); ++i) {
      const std::size_t previousCount = entries.size();
      ListClusters(viewLights[i], static_cast<uint32_t>(unboundedCount + i), slices, entries);
      if (entries.size() > maxIndexCount) {
         entries.resize(previousCount);
         ++result.droppedLightCount;
      }
   }

   // The entries are in order of light. A counting sort puts them in order of cluster: count each
   // cluster's, which says where its list begins, then put each entry in its place.
   for (const ClusterLight& entry : entries) {
      ++result.clusters[entry.cluster].lightCount;
   }
   uint32_t firstIndex = 0;
   for (LightCluster& cluster : result.clusters) {
      cluster.firstIndex = firstIndex;
      firstIndex += cluster.lightCount;
      // Counted again below, as the list is filled.
      cluster.lightCount = 0;
   }
   result.lightIndices.resize(entries.size());
   for (const ClusterLight& entry : entries) {
      LightCluster& cluster = result.clusters[entry.cluster];
      result.lightIndices[cluster.firstIndex + cluster.lightCount++] = entry.light;
   }
   return result;
}


std::size_t
FindLightCluster(const LightClusters& clusters, const float u, const float v, const float depth) {
   const auto toIndex = [](const float value, const uint32_t count) {
      return static_cast<std::size_t>(std::clamp(value, 0.0f, static_cast<float>(count - 1)));
   };
   const std::size_t column = toIndex(u * static_cast<float>(s_LightClusterColumnCount), s_LightClusterColumnCount);
   const std::size_t row = toIndex(v * static_cast<float>(s_LightClusterRowCount), s_LightClusterRowCount);
   const std::size_t slice = toIndex(std::log2(depth) * clusters.sliceScale + clusters.sliceBias, s_LightClusterSliceCount);
   return (slice * s_LightClusterRowCount + row) * s_LightClusterColumnCount + column;
}

}
