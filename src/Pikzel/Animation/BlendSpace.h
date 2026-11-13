#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

// Blend spaces: blending several poses by where a point falls among the places they are put.
//
// A blend space places each of its samples (a walk, a jog, a run, a strafe) at a point in a
// space of one or two parameters, such as speed, or speed and direction. Given a point in that
// space, usually set by gameplay, it works out how much of each sample to blend: all of a
// sample at its own point, and a mix of the samples around anywhere between. This file is the
// geometry of that, and nothing else: which samples to blend and by how much. Blending the
// poses, and keeping their clips in step, is the animation graph's (see AnimationNodes.h).
//
// One dimension
// -------------
// The samples are sorted by position. A point between two neighbours blends those two, linearly
// by how far it is from one to the other; a point beyond the first or last sample gives that
// sample alone. So at most two samples are blended at once, however many there are.
//
// Two dimensions
// --------------
// Two dimensions have no "between two neighbours", so the samples are joined into triangles,
// and a point inside a triangle blends its three corners by the point's barycentric
// coordinates: the weights w0, w1, w2 for which
//
//    p = w0 * a + w1 * b + w2 * c,   w0 + w1 + w2 = 1
//
// Each weight is the area of the triangle the point makes with the opposite edge, divided by the
// whole triangle's area, so it is 1 at its own corner, falls linearly to 0 at the opposite edge,
// and the three always add up to 1. Along an edge, the third weight is 0, and the two triangles
// that share the edge agree on the other two, so the blend changes smoothly as the point crosses
// from one triangle into the next.
//
// Which triangles? Many triangulations join the same points, and long thin triangles blend
// samples that are far apart while passing over nearer ones. A Delaunay triangulation is the one
// in which no sample lies inside the circle through the corners of any triangle (its
// circumcircle); of all triangulations it makes the smallest angle as large as it can be, so it
// avoids slivers wherever the points allow. It is built here by the Bowyer-Watson algorithm,
// once, when the graph is compiled:
//
//  1. Start with one "super" triangle large enough to hold every sample.
//  2. Add the samples one at a time. The triangles whose circumcircles contain the new sample
//     can no longer be Delaunay; together they form a hole shaped like a star around the
//     sample. Remove them, and join each edge of the hole's boundary to the sample.
//  3. Remove every triangle with a corner of the super triangle.
//
// Each step keeps the triangulation Delaunay, so the end result is. It takes O(n^2) time in the
// worst case, which is nothing for the handful of samples a blend space has.
//
// A point outside every triangle (beyond the samples, or in a dent in a triangulation that is not
// quite convex) is moved to the nearest point on the triangulation's outer edges, and blends
// that edge's two samples. Unreal and Unity do the same, which keeps the result one of the
// authored blends rather than extrapolating past them.
//
// Samples that all lie on one line make no triangles. They are then treated as a line, as in one
// dimension: sorted along it, a point blends the two neighbours nearest to it.
//
// The two axes are rarely in the same units: speed in metres per second and direction in
// degrees, say. Triangles, circles and distances depend on how the axes are scaled against each
// other, so the triangulation and the search for the nearest edge both work in coordinates
// scaled to the samples' extent on each axis, as if both ran from 0 to 1. Barycentric
// coordinates do not depend on the scale, so blends inside triangles are as authored.
namespace Pikzel {

// The most samples a blend space blends at once: a triangle's three corners.
inline constexpr std::size_t MaxBlendSpaceWeights = 3;

// How much of a sample to blend.
struct BlendSpaceWeight {
   // The sample, by its index among the blend space's samples.
   uint32_t sample = 0;
   float weight = 0.0f;
};

// The samples a point in a blend space blends, with weights that add up to 1. Samples not
// listed have no weight. Some listed ones may have a weight of 0, or close to it, at the edge
// of a triangle: the caller decides what is too little to be worth blending.
struct BlendSpaceWeights {
   std::array<BlendSpaceWeight, MaxBlendSpaceWeights> weights;
   uint32_t count = 0;

   std::span<const BlendSpaceWeight> Get() const;
};

// The weights of a one-dimensional blend space at x. positions must be sorted from lowest to
// highest, with no two the same; the samples are numbered in that order. No samples give no
// weights.
BlendSpaceWeights ComputeBlendSpaceWeights(std::span<const float> positions, float x);

// A two-dimensional blend space's samples joined up, ready for finding the weights of points.
struct BlendSpaceTriangulation {
   // Each triangle's corners, as sample indices.
   std::vector<std::array<uint32_t, 3>> triangles;
   // The segments a point outside every triangle is moved onto, as pairs of sample indices: the
   // edges of the triangles that only one triangle has, or, for samples on one line, the
   // segments between neighbours along it.
   std::vector<std::array<uint32_t, 2>> edges;
   // The scale (1 / extent) of each axis, by which coordinates are multiplied before distances
   // are compared (see above). 1 for an axis on which every sample is at the same place.
   std::array<float, 2> scale = {1.0f, 1.0f};

   bool operator==(const BlendSpaceTriangulation&) const = default;
};

// The Delaunay triangulation of a two-dimensional blend space's samples (see above). No two
// samples may be at the same point. One sample gives no triangles and no edges; samples on one
// line give edges but no triangles.
BlendSpaceTriangulation TriangulateBlendSpace(std::span<const std::array<float, 2>> positions);

// The weights of a two-dimensional blend space at point, given its samples' positions and their
// triangulation. One sample gives that sample alone, and none gives no weights.
BlendSpaceWeights ComputeBlendSpaceWeights(std::span<const std::array<float, 2>> positions, const BlendSpaceTriangulation& triangulation, std::array<float, 2> point);

}
