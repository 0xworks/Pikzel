#pragma once

#include "Pikzel/Renderer/GpuLight.h"

#include <rtm/matrix4x4f.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// Clustered lighting: working out which lights each part of a view needs, so that a pixel is lit by
// the few that reach it rather than by every light of the scene. Nothing here touches the GPU, so
// it can be tested on its own.
//
// Why clusters
// ------------
// A forward renderer lights a surface as it draws it, so its shader has to be given the lights.
// Looping over all of them for every pixel costs pixels times lights, though most lamps have a short
// range and light a small part of the image. Tiled lighting divides the image into tiles and lists
// the lights of each, but a tile sees everything from the camera to the horizon: where a near
// object stands before a distant street, its pixels loop over the lamps of both. Clustered lighting
// (Olsson, Billeter and Assarsson 2012, "Clustered Deferred and Forward Shading") divides the view
// by depth as well. It needs no depth buffer, so transparent surfaces are lit in the same way.
//
// The grid
// --------
// The view is divided into columns and rows of equal size on screen, and into slices of depth. What
// a tile covers grows in proportion to its distance, so the slices grow too, each a fixed factor
// deeper than the one before, which keeps clusters about as deep as they are wide. A point's slice
// then follows from the logarithm of its depth:
//
//    slice = floor(log2(depth) * sliceScale + sliceBias)
//
// The projection has no far plane, so the slices span only the depths the lights reach, found afresh
// for each view. The first slice is apart from the rest: it holds everything nearer than that, where
// there is usually no light to list. Anything further shares the last.
//
// The lists
// ---------
// Each light is tested against the clusters around it, and every cluster it may reach gets its
// index. The lists are packed one after another into a single array, and each cluster says where
// its own begins and how long it is. The tests err on one side only: a light may be listed in a
// cluster it just misses, which costs a little time, but never missing from one it reaches, which
// would show as a block of the image without its light.
//
// This runs on the CPU, where it is easy to follow and to test, and it is fast enough for hundreds
// of lights. Engines with thousands build the lists in a compute shader.
namespace Pikzel {

// Must match LIGHT_CLUSTER_COLUMNS, LIGHT_CLUSTER_ROWS and LIGHT_CLUSTER_SLICES in Model.slang.
// Sixteen by nine makes square tiles on a widescreen display. On any other shape the tiles are
// stretched, which makes the lists less tight but no less correct.
constexpr uint32_t s_LightClusterColumnCount = 16;
constexpr uint32_t s_LightClusterRowCount = 9;
constexpr uint32_t s_LightClusterSliceCount = 24;
constexpr uint32_t s_LightClusterCount = s_LightClusterColumnCount * s_LightClusterRowCount * s_LightClusterSliceCount;

// The most entries the lists of one view may have between them, 16 MB of them: room for over a
// thousand lights that each reach every cluster, or many thousands of ordinary lamps. It is there so
// that a scene gone wrong cannot use up the GPU's memory.
constexpr std::size_t s_MaxLightClusterIndices = std::size_t{4} * 1024 * 1024;

// The camera the grid divides the view of. The same values as the view's matrices are made from (see
// Camera.h).
struct LightClusterView {
   rtm::matrix4x4f viewMatrix = rtm::matrix_identity();
   float verticalFov = 1.0f;
   float aspectRatio = 1.0f;
   float nearDistance = 0.1f;
};

// Mirrors LightCluster in Model.slang: which part of the shared list of light indices is one
// cluster's.
struct LightCluster {
   uint32_t firstIndex = 0;
   uint32_t lightCount = 0;
};

static_assert(offsetof(LightCluster, lightCount) == 4);
static_assert(sizeof(LightCluster) == 8);

struct LightClusters {
   // Every cluster: along each row from the left, the rows from the top of the image down, the
   // slices from the nearest.
   std::vector<LightCluster> clusters;
   // The clusters' lists, one after another: indices into the lights the clusters were built from.
   std::vector<uint32_t> lightIndices;
   // Turn a depth into its slice, as above.
   float sliceScale = 0.0f;
   float sliceBias = 0.0f;
   // How many lights were left out of every list, for want of room.
   uint32_t droppedLightCount = 0;
};

// Lists the lights that reach each cluster of the view. The first unboundedCount of lights are left
// out, for the caller to light every pixel with. They are those that reach everywhere (see
// IsUnboundedLight), which every cluster would list; the rest must have a range.
//
// If the lists would come to more than maxIndexCount entries, a light that does not fit is left out
// of all of them, rather than of some, which would cut its light off at the edge of a cluster. The
// first lights are the last to go, so give the most important ones first.
LightClusters BuildLightClusters(const LightClusterView& view, std::span<const GpuLight> lights, std::size_t unboundedCount, std::size_t maxIndexCount = s_MaxLightClusterIndices);

// The index of the cluster that holds a point: u and v are where it is in the image, from 0 to 1
// from the left and from the top, and depth its distance from the camera along the view direction.
// The same as FindLightCluster in Model.slang.
std::size_t FindLightCluster(const LightClusters& clusters, float u, float v, float depth);

}
