#include "Pikzel/Animation/BlendSpace.h"
#include "Pikzel/Core/Assert.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numeric>
#include <utility>

namespace Pikzel {

namespace {

// Points in the scaled space the triangulation works in. Doubles, so that the circumcircle test,
// which multiplies squared distances by areas, keeps its precision against the large super
// triangle.
struct Point {
   double x = 0.0;
   double y = 0.0;
};


// Twice the signed area of the triangle abc: positive if a, b, c go round anticlockwise.
double
Orientation(const Point& a, const Point& b, const Point& c) {
   return (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
}


// Whether d is inside the circumcircle of the anticlockwise triangle abc. This is the standard
// "incircle" determinant: lifting each point onto the paraboloid z = x^2 + y^2 turns "inside the
// circle through a, b, c" into "below the plane through their lifted points", which is the sign
// of a 3x3 determinant, written out here with d moved to the origin.
bool
IsInCircumcircle(const Point& a, const Point& b, const Point& c, const Point& d) {
   const double adx = a.x - d.x;
   const double ady = a.y - d.y;
   const double bdx = b.x - d.x;
   const double bdy = b.y - d.y;
   const double cdx = c.x - d.x;
   const double cdy = c.y - d.y;
   const double determinant = (adx * adx + ady * ady) * (bdx * cdy - cdx * bdy) - (bdx * bdx + bdy * bdy) * (adx * cdy - cdx * ady) + (cdx * cdx + cdy * cdy) * (adx * bdy - bdx * ady);
   // Points on the circle (four samples on a square's corners, say) count as outside: either
   // diagonal is then Delaunay, and the triangles already made are kept.
   return determinant > 1e-12;
}


// An edge with its corners in order, so that the same edge of two triangles compares equal.
std::array<uint32_t, 2>
MakeEdge(const uint32_t a, const uint32_t b) {
   return a < b ? std::array{a, b} : std::array{b, a};
}


// The closest point to p on the segment from a to b, as how far along it is: 0 at a, 1 at b.
float
ClosestOnSegment(const std::array<float, 2>& a, const std::array<float, 2>& b, const std::array<float, 2>& p) {
   const float dx = b[0] - a[0];
   const float dy = b[1] - a[1];
   const float lengthSquared = dx * dx + dy * dy;
   if (!(lengthSquared > 0.0f)) {
      return 0.0f;
   }
   return std::clamp(((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / lengthSquared, 0.0f, 1.0f);
}

}


std::span<const BlendSpaceWeight>
BlendSpaceWeights::Get() const {
   return std::span(weights).first(count);
}


BlendSpaceWeights
ComputeBlendSpaceWeights(const std::span<const float> positions, const float x) {
   BlendSpaceWeights result;
   if (positions.empty()) {
      return result;
   }
   const auto last = static_cast<uint32_t>(positions.size() - 1);
   // Comparisons with NaN are false, so a NaN would fall through to the blend below with a
   // weight of NaN: it gives the first sample instead.
   if (!(x > positions.front())) {
      result.weights[result.count++] = {.sample = 0, .weight = 1.0f};
      return result;
   }
   if (x >= positions.back()) {
      result.weights[result.count++] = {.sample = last, .weight = 1.0f};
      return result;
   }
   // The first sample beyond x, which is not the first sample, since x is beyond that.
   const auto upper = static_cast<uint32_t>(std::ranges::upper_bound(positions, x) - positions.begin());
   const uint32_t lower = upper - 1;
   const float t = (x - positions[lower]) / (positions[upper] - positions[lower]);
   result.weights[result.count++] = {.sample = lower, .weight = 1.0f - t};
   result.weights[result.count++] = {.sample = upper, .weight = t};
   return result;
}


BlendSpaceTriangulation
TriangulateBlendSpace(const std::span<const std::array<float, 2>> positions) {
   BlendSpaceTriangulation result;
   const auto count = static_cast<uint32_t>(positions.size());
   if (count < 2) {
      return result;
   }

   // Scale each axis to the samples' extent on it (see BlendSpace.h).
   std::array<float, 2> minimum = positions.front();
   std::array<float, 2> maximum = positions.front();
   for (const std::array<float, 2>& position : positions) {
      for (std::size_t axis = 0; axis < 2; ++axis) {
         minimum[axis] = std::min(minimum[axis], position[axis]);
         maximum[axis] = std::max(maximum[axis], position[axis]);
      }
   }
   for (std::size_t axis = 0; axis < 2; ++axis) {
      const float extent = maximum[axis] - minimum[axis];
      result.scale[axis] = extent > 0.0f ? 1.0f / extent : 1.0f;
   }
   std::vector<Point> points;
   points.reserve(count + 3);
   for (const std::array<float, 2>& position : positions) {
      points.push_back({(position[0] - minimum[0]) * result.scale[0], (position[1] - minimum[1]) * result.scale[1]});
   }

   // The samples now lie in the unit square. The super triangle is far larger than it, so that
   // its corners are far enough away not to change which triangles near the samples are
   // Delaunay; a corner near the samples would bend the triangulation's outer edges inwards.
   constexpr double s_SuperSize = 1000.0;
   points.push_back({0.5 - s_SuperSize, 0.5 - s_SuperSize});
   points.push_back({0.5 + s_SuperSize, 0.5 - s_SuperSize});
   points.push_back({0.5, 0.5 + s_SuperSize});
   std::vector<std::array<uint32_t, 3>> triangles = {{count, count + 1, count + 2}};

   std::vector<std::array<uint32_t, 2>> hole;
   for (uint32_t sample = 0; sample < count; ++sample) {
      const Point& point = points[sample];
      // The triangles whose circumcircles contain the sample are removed, and the edges of the
      // hole they leave are those that only one of them has.
      hole.clear();
      std::erase_if(triangles, [&](const std::array<uint32_t, 3>& triangle) {
         if (!IsInCircumcircle(points[triangle[0]], points[triangle[1]], points[triangle[2]], point)) {
            return false;
         }
         for (std::size_t i = 0; i < 3; ++i) {
            const std::array<uint32_t, 2> edge = MakeEdge(triangle[i], triangle[(i + 1) % 3]);
            if (const auto shared = std::ranges::find(hole, edge); shared != hole.end()) {
               hole.erase(shared);
            } else {
               hole.push_back(edge);
            }
         }
         return true;
      });
      // Each edge of the hole is joined to the sample, keeping every triangle anticlockwise.
      for (const std::array<uint32_t, 2>& edge : hole) {
         std::array<uint32_t, 3> triangle = {edge[0], edge[1], sample};
         if (Orientation(points[triangle[0]], points[triangle[1]], points[triangle[2]]) < 0.0) {
            std::swap(triangle[0], triangle[1]);
         }
         triangles.push_back(triangle);
      }
   }

   // Triangles with a corner of the super triangle go, and so do any with no area, which
   // samples on one line can leave: they blend nothing that their edges do not.
   std::erase_if(triangles, [&](const std::array<uint32_t, 3>& triangle) {
      return triangle[0] >= count || triangle[1] >= count || triangle[2] >= count || Orientation(points[triangle[0]], points[triangle[1]], points[triangle[2]]) < 1e-9;
   });
   result.triangles = std::move(triangles);

   if (!result.triangles.empty()) {
      // The outer edges: those that only one triangle has.
      std::vector<std::array<uint32_t, 2>> edges;
      for (const std::array<uint32_t, 3>& triangle : result.triangles) {
         for (std::size_t i = 0; i < 3; ++i) {
            edges.push_back(MakeEdge(triangle[i], triangle[(i + 1) % 3]));
         }
      }
      std::ranges::sort(edges);
      for (std::size_t i = 0; i < edges.size();) {
         std::size_t next = i + 1;
         while (next < edges.size() && edges[next] == edges[i]) {
            ++next;
         }
         if (next - i == 1) {
            result.edges.push_back(edges[i]);
         }
         i = next;
      }
      return result;
   }

   // The samples are on one line: sorted along it, each joined to the next. The line's direction
   // is from the first sample to the one farthest from it.
   const auto distanceFromFirst = [&](const uint32_t sample) {
      const double dx = points[sample].x - points[0].x;
      const double dy = points[sample].y - points[0].y;
      return dx * dx + dy * dy;
   };
   std::vector<uint32_t> order(count);
   std::iota(order.begin(), order.end(), 0u);
   const uint32_t farthest = *std::ranges::max_element(order, {}, distanceFromFirst);
   const Point direction = {points[farthest].x - points[0].x, points[farthest].y - points[0].y};
   std::ranges::sort(order, {}, [&](const uint32_t sample) {
      return (points[sample].x - points[0].x) * direction.x + (points[sample].y - points[0].y) * direction.y;
   });
   for (std::size_t i = 0; i + 1 < order.size(); ++i) {
      result.edges.push_back({order[i], order[i + 1]});
   }
   return result;
}


BlendSpaceWeights
ComputeBlendSpaceWeights(const std::span<const std::array<float, 2>> positions, const BlendSpaceTriangulation& triangulation, std::array<float, 2> point) {
   BlendSpaceWeights result;
   if (positions.empty()) {
      return result;
   }
   if (positions.size() == 1) {
      result.weights[result.count++] = {.sample = 0, .weight = 1.0f};
      return result;
   }
   // A NaN would make every test below fail: it is taken as 0, as a NaN blend weight is.
   for (float& coordinate : point) {
      if (std::isnan(coordinate)) {
         coordinate = 0.0f;
      }
   }
   const auto scaled = [&](const std::array<float, 2>& position) {
      return std::array{position[0] * triangulation.scale[0], position[1] * triangulation.scale[1]};
   };
   const std::array<float, 2> p = scaled(point);

   // A point a little outside a triangle, by rounding, still counts as inside it.
   constexpr float s_Tolerance = 1e-5f;
   for (const std::array<uint32_t, 3>& triangle : triangulation.triangles) {
      const std::array<float, 2> a = scaled(positions[triangle[0]]);
      const std::array<float, 2> b = scaled(positions[triangle[1]]);
      const std::array<float, 2> c = scaled(positions[triangle[2]]);
      // Barycentric coordinates by Cramer's rule: p - a = w1 (b - a) + w2 (c - a).
      const float abx = b[0] - a[0];
      const float aby = b[1] - a[1];
      const float acx = c[0] - a[0];
      const float acy = c[1] - a[1];
      const float apx = p[0] - a[0];
      const float apy = p[1] - a[1];
      const float area = abx * acy - acx * aby;
      if (area == 0.0f) {
         continue;
      }
      const float w1 = (apx * acy - acx * apy) / area;
      const float w2 = (abx * apy - apx * aby) / area;
      const float w0 = 1.0f - w1 - w2;
      if (w0 < -s_Tolerance || w1 < -s_Tolerance || w2 < -s_Tolerance) {
         continue;
      }
      // Clamped and renormalised, so that rounding never gives a weight below 0 or a total
      // other than 1.
      const std::array clamped = {std::max(w0, 0.0f), std::max(w1, 0.0f), std::max(w2, 0.0f)};
      const float total = clamped[0] + clamped[1] + clamped[2];
      for (std::size_t i = 0; i < 3; ++i) {
         result.weights[result.count++] = {.sample = triangle[i], .weight = clamped[i] / total};
      }
      return result;
   }

   // Outside every triangle: the nearest point on the outer edges.
   float nearestDistance = std::numeric_limits<float>::infinity();
   for (const std::array<uint32_t, 2>& edge : triangulation.edges) {
      const std::array<float, 2> a = scaled(positions[edge[0]]);
      const std::array<float, 2> b = scaled(positions[edge[1]]);
      const float t = ClosestOnSegment(a, b, p);
      const float dx = a[0] + t * (b[0] - a[0]) - p[0];
      const float dy = a[1] + t * (b[1] - a[1]) - p[1];
      const float distance = dx * dx + dy * dy;
      if (distance < nearestDistance) {
         nearestDistance = distance;
         result.count = 2;
         result.weights[0] = {.sample = edge[0], .weight = 1.0f - t};
         result.weights[1] = {.sample = edge[1], .weight = t};
      }
   }
   PKZL_CORE_ASSERT(result.count > 0, "A triangulation of two or more samples has edges");
   return result;
}

}
