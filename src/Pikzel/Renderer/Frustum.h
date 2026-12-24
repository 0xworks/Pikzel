#pragma once

#include <rtm/types.h>

#include <array>

namespace Pikzel {

// The planes around the volume a view-projection matrix sees: everything that lands inside clip
// space, x and y from -w to +w and depth from 0 to w. Made once for a view, and then tested
// against everything that might be drawn in it.
//
// Each plane is (a, b, c, d), with ax + by + cz + d the signed distance of a point (x, y, z) from
// it, positive inside. A plane of all zeros constrains nothing.
struct Frustum {
   std::array<rtm::vector4f, 6> planes;
};

// Reads the frustum's planes straight out of the matrix (Gribb and Hartmann 2001).
// A point p in homogeneous coordinates becomes clip = p * M, so each clip component is p
// dotted with a column of M. "x >= -w" is then p . (column3 + column0) >= 0: a plane
// equation, with the plane's normal and offset in that sum of columns. The five planes are
// left, right, bottom, top, and the near plane (depth <= w, under reversed-Z). The far plane
// (depth >= 0) is tested too when the projection has one: the engine's perspective
// projection puts it at infinity, which makes its plane equation degenerate, and its plane is
// left as zeros.
Frustum CreateFrustum(const rtm::matrix4x4f& viewProjection);

// Whether a sphere overlaps the frustum. Used to skip drawing objects that cannot appear in a
// view, such as a shadow map's.
//
// A sphere is outside if it lies entirely behind any one plane. The test is conservative: a
// sphere just outside a corner of the frustum, but not entirely behind any single plane, is
// not culled, and is then drawn for nothing. That is the usual trade for a test this cheap.
bool IsSphereInFrustum(const Frustum& frustum, rtm::vector4f center, float radius);

}
