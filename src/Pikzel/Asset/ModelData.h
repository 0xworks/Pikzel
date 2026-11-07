#pragma once

#include "Pikzel/Asset/Image.h"

#include <rtm/types.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// The engine's in-memory representation of an imported model: meshes, materials, images
// and the node hierarchy that places meshes in the scene.
//
// This sits between source assets and the renderer. Importers (GltfImporter.h) produce it
// from source files, without needing a GPU; programs turn it into GPU resources. It is
// defined by the engine rather than by any file format, so the renderer never sees glTF,
// and later importers or a compiled engine format can produce the same structures. For now
// programs import source files directly when they start; an asset compiler would instead
// import once, offline, and save the result in a form that loads without parsing.
//
// Indices into the arrays (ModelData::meshes, ::materials, ::images, ::nodes) are how the
// parts refer to each other.
namespace Pikzel {

// One vertex, laid out to be copied straight into a vertex buffer.
//
// Positions and normals are in the mesh's own (local) space. Texture coordinates follow
// glTF: (0, 0) is the top-left corner of the image.
//
// Only what the renderer uses is kept. Tangents (for normal mapping), further texture
// coordinate sets, vertex colors, and joint indices and weights (for skinning) will be
// added as the renderer and animation system come to need them.
struct MeshVertex {
   std::array<float, 3> position = {};
   std::array<float, 3> normal = {};
   std::array<float, 2> uv = {};
};

static_assert(sizeof(MeshVertex) == 32);

struct BoundingBox {
   rtm::vector4f min;
   rtm::vector4f max;
};

// A run of triangles drawn with one material: a glTF "primitive".
//
// All of a model's vertices and indices are kept in two shared arrays (ModelData::vertices
// and ::indices), so a renderer can put them in one vertex buffer and one index buffer and
// bind them once. A submesh is a range within them. Its indices count from its own first
// vertex, baseVertex, which is added back when drawing (the vertexOffset of
// CommandList::DrawIndexed). This keeps index values small and independent of where the
// submesh landed in the shared arrays.
struct SubmeshData {
   uint32_t firstIndex = 0;
   uint32_t indexCount = 0;
   uint32_t baseVertex = 0;
   uint32_t vertexCount = 0;

   // Index into ModelData::materials. Empty means glTF's default material: white,
   // fully rough, fully metallic and opaque.
   std::optional<uint32_t> material;

   // In the mesh's local space.
   BoundingBox bounds;
};

struct MeshData {
   std::string name;
   std::vector<SubmeshData> submeshes;
   BoundingBox bounds;
};

// How a material's alpha (base color alpha) is used.
enum class AlphaMode : uint8_t {
   // Alpha is ignored; the surface is fully opaque.
   Opaque,
   // A cut-out: fragments with alpha below alphaCutoff are discarded, the rest are opaque.
   // Suits foliage and fences, and needs no sorting.
   Mask,
   // Alpha blending. Blended surfaces must be drawn after opaque ones, back to front.
   Blend,
};

// A glTF metallic-roughness material.
//
// Factors multiply the matching texture (or stand alone when there is no texture). Colors
// are linear. Image references are indices into ModelData::images.
//
// The importer keeps the whole material, including the parts the renderer does not use
// yet, so that physically based shading can be added without changing the importer.
struct MaterialData {
   std::string name;

   std::array<float, 4> baseColorFactor = {1.0f, 1.0f, 1.0f, 1.0f};
   std::optional<uint32_t> baseColorImage;

   // Metalness is read from the blue channel and roughness from the green channel of the
   // same image.
   float metallicFactor = 1.0f;
   float roughnessFactor = 1.0f;
   std::optional<uint32_t> metallicRoughnessImage;

   std::optional<uint32_t> normalImage;
   float normalScale = 1.0f;

   std::optional<uint32_t> occlusionImage;
   float occlusionStrength = 1.0f;

   std::array<float, 3> emissiveFactor = {0.0f, 0.0f, 0.0f};
   std::optional<uint32_t> emissiveImage;

   AlphaMode alphaMode = AlphaMode::Opaque;
   float alphaCutoff = 0.5f;

   // Double-sided surfaces are drawn from both sides (without back-face culling), with
   // their normals flipped on the back.
   bool isDoubleSided = false;
};

// A node in the scene hierarchy. A node's transform is relative to its parent, and places
// the node's mesh (if it has one) and its children.
//
// The transform is kept as separate rotation, translation and scale (RTM's vqvf), as glTF
// stores it, because that is the form animation works on: animation channels replace one
// component at a time.
struct NodeData {
   std::string name;
   rtm::vqvf localTransform;
   std::optional<uint32_t> mesh;
   std::optional<uint32_t> parent;
   std::vector<uint32_t> children;
};

struct ModelData {
   std::vector<MeshVertex> vertices;
   std::vector<uint32_t> indices;

   std::vector<MeshData> meshes;
   std::vector<MaterialData> materials;
   std::vector<ImageData> images;

   std::vector<NodeData> nodes;
   // The nodes of the model's scene that have no parent: where traversal starts.
   std::vector<uint32_t> rootNodes;
};

// Returns each node's world transform (the transform from its local space to the model's
// space), indexed like ModelData::nodes. A node's world transform is its local transform
// followed by its parent's world transform. Nodes not reachable from rootNodes get the
// identity.
std::vector<rtm::matrix3x4f> ComputeWorldTransforms(const ModelData& model);

}
