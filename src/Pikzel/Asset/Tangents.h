#pragma once

#include "Pikzel/Asset/ModelData.h"

#include <cstdint>
#include <vector>

namespace Pikzel {

// Generates MikkTSpace tangents for an indexed triangle list, as importers do for normal-mapped
// meshes whose file has none (glTF requires it; FBX tangents are not trusted, see
// FbxImporter.h).
//
// A normal map holds normals relative to a tangent frame, and only decodes correctly in the
// frame the baking tool used. MikkTSpace is the de facto standard for that frame, and it is
// defined per triangle corner, not per vertex: corners that share a vertex can need
// different tangents, for example on either side of a UV seam or of a mirrored texture.
// So the triangles are first split into separate corners, MikkTSpace fills in each corner's
// tangent, and corners that came out identical in every attribute are merged back into one
// vertex. vertices, skinVertices and indices are all replaced.
//
// Texture coordinates are given to MikkTSpace with v flipped (1 - v). The engine puts (0, 0)
// at the top-left of an image, as glTF does, while tangent-space normal maps (and the bakers
// that make them) expect the bitangent to point up the image, the OpenGL convention.
//
// skinVertices is either empty or parallel to vertices. Skinning data, if there is any,
// travels with each corner, and corners are only merged if it matches too.
//
// Throws std::runtime_error if MikkTSpace fails.
void GenerateTangents(std::vector<MeshVertex>& vertices, std::vector<SkinVertex>& skinVertices, std::vector<uint32_t>& indices);

}
