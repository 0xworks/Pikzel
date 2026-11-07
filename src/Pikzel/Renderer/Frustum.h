#pragma once

#include <rtm/types.h>

namespace Pikzel {

// Whether a sphere overlaps the volume a view-projection matrix sees: everything that lands
// inside clip space, x and y from -w to +w and depth from 0 to w. Used to skip drawing
// objects that cannot appear in a view, such as a shadow map's.
//
// The test reads the frustum's planes straight out of the matrix (Gribb and Hartmann 2001).
// A point p in homogeneous coordinates becomes clip = p * M, so each clip component is p
// dotted with a column of M. "x >= -w" is then p . (column3 + column0) >= 0: a plane
// equation, with the plane's normal and offset in that sum of columns. The five planes are
// left, right, bottom, top, and the near plane (depth <= w, under reversed-Z). The far plane
// (depth >= 0) is tested too when the projection has one: the engine's perspective
// projection puts it at infinity, which makes its plane equation degenerate, and it is
// skipped.
//
// A sphere is outside if it lies entirely behind any one plane. The test is conservative: a
// sphere just outside a corner of the frustum, but not entirely behind any single plane, is
// not culled, and is then drawn for nothing. That is the usual trade for a test this cheap.
bool IsSphereInFrustum(const rtm::matrix4x4f& viewProjection, rtm::vector4f center, float radius);

}
