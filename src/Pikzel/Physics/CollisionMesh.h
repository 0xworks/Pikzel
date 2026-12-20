#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// Collision shapes made from a model's triangles, for Colliders whose Shape is ConvexHull or Mesh.
//
// Both are slow to make and quick to use: a hull has to be found (quickhull), and a mesh needs its
// triangles sorted into a tree, so that a query looks at a few of them rather than all, and its
// edges classified, so that a ball rolling across a flat floor does not catch on the seams between
// its triangles. So they are made once, when the model is compiled ("cooked"), and only copied
// into memory when a game loads them. No GPU is needed for either.
//
// Box3D's hulls and meshes are single blocks of memory that refer to their own parts by offset
// rather than by pointer, so a cooked shape is exactly that block: it can be saved to a file and
// used wherever it is loaded. Each block starts with a version number of Box3D's, which changes
// when its layout does, and which CheckCollisionMesh checks.
namespace Pikzel {

struct CollisionMesh {
   // The box around the triangles it was cooked from, in their space.
   std::array<float, 3> boundsMin = {};
   std::array<float, 3> boundsMax = {};
   // A b3HullData: the smallest convex shape around every vertex, simplified to at most
   // CollisionHullMaxVertices. Empty if the vertices have no volume (a flat plane, say).
   std::vector<std::byte> hull;
   // A b3MeshData: every triangle but those too small to matter, with their tree. Solid from the
   // front only, the side its triangles are wound counter-clockwise seen from. Empty if no triangle
   // is big enough.
   std::vector<std::byte> triangles;
};

// Box3D limits a hull to 128 edges. A hull of V vertices has at most 3V - 6 (when every face is a
// triangle), so one of 44 always fits. Quickhull adds the furthest vertex first, so the vertices
// left out of a detailed model's hull are those that change its shape least.
constexpr int CollisionHullMaxVertices = 44;

// Cooks triangles, given as three indices into positions each. May be called from any thread.
CollisionMesh CookCollisionMesh(std::span<const std::array<float, 3>> positions, std::span<const uint32_t> indices);

// Throws std::runtime_error if mesh's hull or triangles are not of the size and version the
// physics engine expects, as for one read from a file cooked by another version of it.
void CheckCollisionMesh(const CollisionMesh& mesh);

// An edge between two faces, in the mesh's own space, for tools to draw.
struct CollisionMeshEdge {
   std::array<float, 3> from = {};
   std::array<float, 3> to = {};
};

// Appends every edge of the hull or of the triangles, each once, to edges.
void ListHullEdges(const CollisionMesh& mesh, std::vector<CollisionMeshEdge>& edges);
void ListTriangleEdges(const CollisionMesh& mesh, std::vector<CollisionMeshEdge>& edges);

// How many triangles the mesh kept.
std::size_t GetTriangleCount(const CollisionMesh& mesh);

}
