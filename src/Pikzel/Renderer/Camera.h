#pragma once

#include <rtm/types.h>

#include <cstdint>

// View and projection matrices, following the engine's coordinate conventions.
//
// Coordinate system
// -----------------
// World and view space are right-handed with +Y up, and a camera looks down its -Z axis,
// with +X to its right. These are glTF's conventions, the engine's main asset format, so
// imported scenes need no conversion. (RTM's own camera helpers are left-handed, looking
// down +Z, which is why the engine does not use them.)
//
// Clip space follows D3D: x and y from -1 to +1 with +y up, and depth from 0 to 1. NRI
// adjusts Vulkan's viewport so that the same holds there.
//
// Reversed-Z
// ----------
// The projection maps the near plane to depth 1 and infinitely distant points to depth 0:
// the reverse of the traditional mapping. Perspective projection makes depth proportional
// to 1/distance, which crowds most of the depth range close to the near plane. Floating
// point numbers are also unevenly spread, with far more representable values near 0 than
// near 1. With traditional depth these two effects pile up at the near plane and leave
// distant geometry with very little precision, causing z-fighting. Reversing the range
// makes them roughly cancel out, giving almost uniform precision at every distance with a
// 32-bit float depth buffer. Precision is good enough that the far plane can be at
// infinity, which removes a parameter that otherwise needs tuning per scene.
//
// The consequences elsewhere are small: the depth buffer is cleared to 0 rather than 1, and
// the depth test passes for greater values rather than smaller ones (CompareOp::Greater,
// the default in GraphicsPipelineSettings).
//
// Matrices use RTM's row-vector convention: p' = p * M, so a world point is taken to clip
// space with p * view * projection (see ShaderTypes.h for how this carries into shaders).
namespace Pikzel {

// Returns the view matrix of a camera at eye, looking at target, with the given up
// direction (usually +Y). The view matrix takes world space to view space; it is the
// inverse of the camera's own transform. up must not be parallel to the view direction.
rtm::matrix4x4f CreateLookAtMatrix(rtm::vector4f eye, rtm::vector4f target, rtm::vector4f up);

// Returns a reversed-Z perspective projection with an infinite far plane.
// verticalFov is the full vertical field of view, in radians; aspectRatio is width / height.
rtm::matrix4x4f CreatePerspectiveMatrix(float verticalFov, float aspectRatio, float nearDistance);

// Returns a reversed-Z orthographic projection of a box in view space: width by height,
// centred on the view axis, from nearDistance to farDistance in front of the camera.
// Orthographic projection keeps parallel lines parallel and sizes independent of distance,
// which is how a directional light (infinitely far away) sees the scene. Unlike the
// perspective projection, depth is linear in distance and the far plane must be finite.
rtm::matrix4x4f CreateOrthographicMatrix(float width, float height, float nearDistance, float farDistance);

// Returns the view matrix for rendering face `face` (0 to 5, in the order +X, -X, +Y, -Y,
// +Z, -Z) of a cube map centred on position, with a 90 degree, square perspective
// projection. The rendered image then lands in the face exactly where the GPU looks when
// the cube is sampled with a world-space direction from position.
//
// The GPU's cube faces are laid out as seen from inside the cube, and that layout is
// left-handed: on the +X face, for example, u increases towards -Z and v towards -Y. A
// right-handed camera looking down +X sees +Z to its right instead, the mirror image. So
// the matrix mirrors view-space x, and like any mirroring transform it reverses the winding
// of every triangle. Rendering through it must cull front faces where it would otherwise
// cull back faces (and back where it would cull front).
rtm::matrix4x4f CreateCubeFaceViewMatrix(rtm::vector4f position, uint32_t face);

}
