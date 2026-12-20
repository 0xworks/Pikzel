#include "Pikzel/Physics/CollisionMesh.h"
#include "Pikzel/Core/Profiler.h"

#include <box3d/collision.h>

#include <algorithm>
#include <cstring>
#include <format>
#include <stdexcept>
#include <string_view>

namespace Pikzel {

namespace {

// Vertices closer than this fraction of the mesh's size are joined into one. Renderers split a
// vertex wherever its normal or texture coordinates change, and two triangles only count as
// neighbours, with a seam to smooth over, if they share vertices.
constexpr float s_WeldFraction = 1e-5f;


template<typename T>
std::vector<std::byte>
CopyBlock(const T& data) {
   const auto* bytes = reinterpret_cast<const std::byte*>(&data);
   return {bytes, bytes + data.byteCount};
}


// The block as Box3D's type, or null if it is empty. A vector's storage is aligned for any
// ordinary type, which is all Box3D needs of a block it did not allocate itself.
template<typename T>
const T*
GetBlock(const std::vector<std::byte>& block) {
   return block.empty() ? nullptr : reinterpret_cast<const T*>(block.data());
}


template<typename T>
void
CheckBlock(const std::vector<std::byte>& block, const uint64_t version, const std::string_view name) {
   if (block.empty()) {
      return;
   }
   if (block.size() < sizeof(T)) {
      throw std::runtime_error(std::format("Corrupt data: {} bytes is too few for a collision {}", block.size(), name));
   }
   T header;
   std::memcpy(&header, block.data(), sizeof(T));
   if (header.version != version) {
      throw std::runtime_error(std::format("The collision {} was cooked by another version of the physics engine", name));
   }
   if (header.byteCount < 0 || static_cast<std::size_t>(header.byteCount) != block.size()) {
      throw std::runtime_error(std::format("Corrupt data: a collision {} of {} bytes says it has {}", name, block.size(), header.byteCount));
   }
}


std::array<float, 3>
ToArray(const b3Vec3& vector) {
   return {vector.x, vector.y, vector.z};
}

}


CollisionMesh
CookCollisionMesh(const std::span<const std::array<float, 3>> positions, const std::span<const uint32_t> indices) {
   PKZL_PROFILE_FUNCTION();
   CollisionMesh result;
   if (positions.empty() || indices.size() < 3) {
      return result;
   }

   std::vector<b3Vec3> points;
   points.reserve(positions.size());
   result.boundsMin = positions.front();
   result.boundsMax = positions.front();
   for (const std::array<float, 3>& position : positions) {
      points.push_back({position[0], position[1], position[2]});
      for (std::size_t axis = 0; axis < 3; ++axis) {
         result.boundsMin[axis] = std::min(result.boundsMin[axis], position[axis]);
         result.boundsMax[axis] = std::max(result.boundsMax[axis], position[axis]);
      }
   }

   if (b3HullData* hull = b3CreateHull(points.data(), static_cast<int>(points.size()), CollisionHullMaxVertices)) {
      result.hull = CopyBlock(*hull);
      b3DestroyHull(hull);
   }

   std::vector<int32_t> triangleIndices(indices.begin(), indices.end());
   const float size = std::max({result.boundsMax[0] - result.boundsMin[0], result.boundsMax[1] - result.boundsMin[1], result.boundsMax[2] - result.boundsMin[2]});
   b3MeshDef meshDef = {};
   meshDef.vertices = points.data();
   meshDef.vertexCount = static_cast<int>(points.size());
   meshDef.indices = triangleIndices.data();
   meshDef.triangleCount = static_cast<int>(triangleIndices.size() / 3);
   meshDef.weldVertices = true;
   meshDef.weldTolerance = s_WeldFraction * size;
   meshDef.identifyEdges = true;
   if (b3MeshData* mesh = b3CreateMesh(&meshDef, nullptr, 0)) {
      result.triangles = CopyBlock(*mesh);
      b3DestroyMesh(mesh);
   }
   return result;
}


void
CheckCollisionMesh(const CollisionMesh& mesh) {
   CheckBlock<b3HullData>(mesh.hull, B3_HULL_VERSION, "hull");
   CheckBlock<b3MeshData>(mesh.triangles, B3_MESH_VERSION, "mesh");
}


void
ListHullEdges(const CollisionMesh& mesh, std::vector<CollisionMeshEdge>& edges) {
   const b3HullData* hull = GetBlock<b3HullData>(mesh.hull);
   if (hull == nullptr) {
      return;
   }
   // Each edge is two half edges, one for the face on each side, running opposite ways. Box3D
   // stores the two together.
   const b3HullHalfEdge* halfEdges = b3GetHullEdges(hull);
   const b3Vec3* points = b3GetHullPoints(hull);
   for (int i = 0; i + 1 < hull->edgeCount; i += 2) {
      edges.push_back({.from = ToArray(points[halfEdges[i].origin]), .to = ToArray(points[halfEdges[i + 1].origin])});
   }
}


void
ListTriangleEdges(const CollisionMesh& mesh, std::vector<CollisionMeshEdge>& edges) {
   const b3MeshData* data = GetBlock<b3MeshData>(mesh.triangles);
   if (data == nullptr) {
      return;
   }
   const b3MeshTriangle* triangles = b3GetMeshTriangles(data);
   const b3Vec3* vertices = b3GetMeshVertices(data);
   const int8_t* angles = b3GetMeshEdgeAngles(data);
   for (int i = 0; i < data->triangleCount; ++i) {
      const std::array<int32_t, 3> corners = {triangles[i].index1, triangles[i].index2, triangles[i].index3};
      for (int edge = 0; edge < 3; ++edge) {
         const int32_t from = corners[edge];
         const int32_t to = corners[(edge + 1) % 3];
         // Two triangles that share an edge run along it in opposite directions, so taking only
         // the upward one takes it once. An edge with no neighbour is always taken.
         const bool isBoundary = angles == nullptr || angles[3 * i + edge] == B3_BOUNDARY_EDGE_ANGLE;
         if (from < to || isBoundary) {
            edges.push_back({.from = ToArray(vertices[from]), .to = ToArray(vertices[to])});
         }
      }
   }
}


std::size_t
GetTriangleCount(const CollisionMesh& mesh) {
   const b3MeshData* data = GetBlock<b3MeshData>(mesh.triangles);
   return data != nullptr ? static_cast<std::size_t>(data->triangleCount) : 0;
}

}
