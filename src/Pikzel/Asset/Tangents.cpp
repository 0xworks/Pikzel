#include "Pikzel/Asset/Tangents.h"

#include <mikktspace.h>

#include <algorithm>
#include <stdexcept>
#include <string_view>
#include <unordered_map>

namespace Pikzel {

void
GenerateTangents(std::vector<MeshVertex>& vertices, std::vector<SkinVertex>& skinVertices, std::vector<uint32_t>& indices) {
   // A corner is a vertex and its skinning data (all zero for an unskinned mesh), kept
   // together so that merging compares both.
   struct Corner {
      MeshVertex vertex;
      SkinVertex skin;
   };
   std::vector<Corner> corners;
   corners.reserve(indices.size());
   for (const uint32_t index : indices) {
      corners.push_back({vertices[index], skinVertices.empty() ? SkinVertex{} : skinVertices[index]});
   }

   // MikkTSpace is a C library: it asks for mesh data through function pointers, passing
   // back the user data pointer. Captureless lambdas convert to plain function pointers.
   SMikkTSpaceInterface callbacks = {};
   callbacks.m_getNumFaces = [](const SMikkTSpaceContext* context) {
      return static_cast<int>(static_cast<std::vector<Corner>*>(context->m_pUserData)->size() / 3);
   };
   callbacks.m_getNumVerticesOfFace = [](const SMikkTSpaceContext*, int) {
      return 3;
   };
   callbacks.m_getPosition = [](const SMikkTSpaceContext* context, float position[], const int face, const int corner) {
      const MeshVertex& vertex = (*static_cast<std::vector<Corner>*>(context->m_pUserData))[face * 3 + corner].vertex;
      std::ranges::copy(vertex.position, position);
   };
   callbacks.m_getNormal = [](const SMikkTSpaceContext* context, float normal[], const int face, const int corner) {
      const MeshVertex& vertex = (*static_cast<std::vector<Corner>*>(context->m_pUserData))[face * 3 + corner].vertex;
      std::ranges::copy(vertex.normal, normal);
   };
   callbacks.m_getTexCoord = [](const SMikkTSpaceContext* context, float uv[], const int face, const int corner) {
      const MeshVertex& vertex = (*static_cast<std::vector<Corner>*>(context->m_pUserData))[face * 3 + corner].vertex;
      uv[0] = vertex.uv[0];
      uv[1] = 1.0f - vertex.uv[1];
   };
   callbacks.m_setTSpaceBasic = [](const SMikkTSpaceContext* context, const float tangent[], const float sign, const int face, const int corner) {
      MeshVertex& vertex = (*static_cast<std::vector<Corner>*>(context->m_pUserData))[face * 3 + corner].vertex;
      vertex.tangent = {tangent[0], tangent[1], tangent[2], sign};
   };

   SMikkTSpaceContext mikkContext = {};
   mikkContext.m_pInterface = &callbacks;
   mikkContext.m_pUserData = &corners;
   if (!genTangSpaceDefault(&mikkContext)) {
      throw std::runtime_error("Tangent generation failed");
   }

   // Merge identical corners. MeshVertex is all floats and SkinVertex four 16-bit joints and
   // four floats, so a Corner has no padding and comparing bytes compares values. (0.0 and
   // -0.0 differ as bytes, which only means two such corners stay separate: harmless.) The
   // keys view into corners, which no longer changes size.
   static_assert(sizeof(Corner) == sizeof(MeshVertex) + sizeof(SkinVertex), "Corner must have no padding");
   const auto bytes = [](const Corner& corner) {
      return std::string_view(reinterpret_cast<const char*>(&corner), sizeof(Corner));
   };
   const bool isSkinned = !skinVertices.empty();
   std::unordered_map<std::string_view, uint32_t> merged;
   merged.reserve(corners.size());
   vertices.clear();
   skinVertices.clear();
   for (std::size_t i = 0; i < corners.size(); ++i) {
      const auto [it, isNew] = merged.try_emplace(bytes(corners[i]), static_cast<uint32_t>(vertices.size()));
      if (isNew) {
         vertices.push_back(corners[i].vertex);
         if (isSkinned) {
            skinVertices.push_back(corners[i].skin);
         }
      }
      indices[i] = it->second;
   }
}

}
