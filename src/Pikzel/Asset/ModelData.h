#pragma once

#include "Pikzel/Asset/Image.h"
#include "Pikzel/Asset/LightType.h"

#include <rtm/types.h>

#include <array>
#include <cstdint>
#include <numbers>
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
// Indices into the arrays (ModelData::meshes, ::materials, ::images, ::lights, ::skins,
// ::nodes) are how the parts refer to each other.
namespace Pikzel {

// One vertex, laid out to be copied straight into a vertex buffer.
//
// Positions, normals and tangents are in the mesh's own (local) space. Texture coordinates
// follow glTF: (0, 0) is the top-left corner of the image.
//
// The tangent, with the normal, defines the frame a normal map's values are relative to:
// xyz points along the surface in the direction texture coordinate u increases, and w
// (+1 or -1) says which way the bitangent, cross(normal, tangent) * w, points, so that it
// follows the direction v decreases (up the image). w is -1 where the texture is mirrored.
// Submeshes whose material has no normal map may have zero tangents, as nothing reads them.
//
// Only what the renderer uses is kept. Further texture coordinate sets and vertex colors
// will be added as the renderer comes to need them. Skinning data is kept apart, in
// SkinVertex.
struct MeshVertex {
   std::array<float, 3> position = {};
   std::array<float, 3> normal = {};
   std::array<float, 2> uv = {};
   std::array<float, 4> tangent = {};
};

static_assert(sizeof(MeshVertex) == 48);

// How a skinned mesh's vertex follows the skeleton: up to four joints, each with a weight.
// The vertex moves with the weighted sum of its joints' movements, so a vertex near an elbow,
// half on the upper arm and half on the forearm, bends smoothly between them.
//
// Joints are indices into the mesh's skin (SkinData::joints), not into the skeleton, as
// glTF stores them. Weights sum to 1; unused slots have weight 0 (and joint 0).
//
// Kept in an array of its own beside a mesh's MeshVertex array, rather than as part of
// MeshVertex: most meshes are not skinned, and should not carry 24 unused bytes per vertex.
// It is never drawn from directly: a compute pass reads both arrays and writes ordinary
// MeshVertex vertices in the current pose (see docs/Animation.md).
struct SkinVertex {
   std::array<uint16_t, 4> joints = {};
   std::array<float, 4> weights = {};
};

static_assert(sizeof(SkinVertex) == 24);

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
   // Whether the mesh's vertices have skinning data (ModelData::skinVertices). A node that
   // places it says which skin binds it to the hierarchy (NodeData::skin).
   bool isSkinned = false;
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

   // KHR_materials_specular: how strongly a dielectric (non-metal) reflects specularly. The
   // weight scales the whole specular lobe and is read from the alpha channel of its image;
   // the color tints the reflectance seen head-on, and is read from the RGB channels of its
   // (sRGB) image. The defaults leave glTF's standard dielectric unchanged. Neither affects
   // metals.
   float specularFactor = 1.0f;
   std::optional<uint32_t> specularImage;
   std::array<float, 3> specularColorFactor = {1.0f, 1.0f, 1.0f};
   std::optional<uint32_t> specularColorImage;

   AlphaMode alphaMode = AlphaMode::Opaque;
   float alphaCutoff = 0.5f;

   // Double-sided surfaces are drawn from both sides (without back-face culling), with
   // their normals flipped on the back.
   bool isDoubleSided = false;
};

// A punctual light: one that emits from a single point or direction, with no area (glTF's
// KHR_lights_punctual). Area lights, which give soft highlights and shadows, are not
// representable here.
//
// A light has no position or direction of its own. The node it is attached to places it,
// and directional and spot lights shine along that node's local -Z axis.
//
// Intensities are photometric, as in glTF, so lights from different sources can be mixed
// and a renderer can treat them like a camera treats real light (see the exposure notes in
// docs/Lighting.md):
//  - directional lights give an illuminance, in lux (lumens per square metre), the same at
//    every distance;
//  - point and spot lights give a luminous intensity, in candela (lumens per steradian),
//    and the illuminance they produce falls off with the square of the distance.
struct LightData {
   std::string name;
   LightType type = LightType::Point;

   // Linear color. Multiplied by intensity.
   std::array<float, 3> color = {1.0f, 1.0f, 1.0f};
   float intensity = 1.0f;

   // Point and spot lights only: the distance beyond which the light has no effect. Empty
   // means unlimited, with the inverse-square falloff never quite reaching zero.
   std::optional<float> range;

   // Spot lights only: angles from the cone's axis, in radians. Full intensity inside the
   // inner angle, fading to nothing at the outer angle.
   float innerConeAngle = 0.0f;
   float outerConeAngle = std::numbers::pi_v<float> / 4.0f; // glTF's default
};

// A node in the scene hierarchy. A node's transform is relative to its parent, and places
// the node's mesh and light (if it has them) and its children.
//
// The transform is kept as separate rotation, translation and scale (RTM's vqvf), as glTF
// stores it, because that is the form animation works on: animation channels replace one
// component at a time.
struct NodeData {
   std::string name;
   rtm::vqvf localTransform;
   std::optional<uint32_t> mesh;
   // Index into ModelData::lights.
   std::optional<uint32_t> light;
   // Index into ModelData::skins: the joints that the node's mesh is bound to. Only
   // meaningful with a mesh that has skinning data.
   std::optional<uint32_t> skin;
   std::optional<uint32_t> parent;
   std::vector<uint32_t> children;
};

// How a skinned mesh is bound to the node hierarchy: a glTF skin.
//
// joints lists the nodes the mesh's vertices follow; a SkinVertex's joint indices index into
// it. Each joint's inverse bind matrix takes a point from the mesh's space, as it was when it
// was bound to the skeleton, into the joint's own space at that moment. A skinned vertex is
// then placed by each of its joints as
//
//    v * inverseBindMatrices[j] * (joint j's current model transform)
//
// (row vectors), and the results blended by weight: in the bind pose this puts every vertex
// back where it was; as joint j moves, the vertices bound to it move with it.
struct SkinData {
   std::string name;
   // Node indices.
   std::vector<uint32_t> joints;
   // One per joint. The identity when the file gives none.
   std::vector<rtm::matrix3x4f> inverseBindMatrices;
};

// Which part of a node's transform an animation channel drives.
enum class AnimationPath : uint8_t {
   Translation,
   Rotation,
   Scale,
};

// How an animation channel's value is found between its keyframes, as glTF defines:
enum class AnimationInterpolation : uint8_t {
   // A straight line from one key to the next (for rotations, the shorter arc between them).
   Linear,
   // Each key's value holds until the next key.
   Step,
   // A cubic Hermite spline, with an in-tangent and out-tangent at each key.
   CubicSpline,
};

// One part of one node's transform, keyed over time: a glTF animation channel and its
// sampler, kept in glTF's form. Turning channels into clips, resampled at a fixed rate in a
// skeleton's joint order, is the splitter's job (see SplitModel).
struct AnimationChannelData {
   uint32_t node = 0;
   AnimationPath path = AnimationPath::Translation;
   AnimationInterpolation interpolation = AnimationInterpolation::Linear;
   // Key times, in seconds, in increasing order.
   std::vector<float> times;
   // A value per key: a translation or scale (w unused), or a rotation as a quaternion (x, y,
   // z, w). A cubic spline has three per key, in-tangent, value and out-tangent, in that order.
   std::vector<rtm::vector4f> values;
};

// A glTF animation: channels meant to play together, such as a character's walk.
struct AnimationData {
   std::string name;
   std::vector<AnimationChannelData> channels;
};

struct ModelData {
   std::vector<MeshVertex> vertices;
   std::vector<uint32_t> indices;
   // Empty if no mesh is skinned. Otherwise one per vertex, parallel to vertices, with
   // all-zero weights for the vertices of meshes that are not skinned.
   std::vector<SkinVertex> skinVertices;

   std::vector<MeshData> meshes;
   std::vector<MaterialData> materials;
   std::vector<ImageData> images;
   std::vector<LightData> lights;
   std::vector<SkinData> skins;
   std::vector<AnimationData> animations;

   std::vector<NodeData> nodes;
   // The nodes of the model's scene that have no parent: where traversal starts.
   std::vector<uint32_t> rootNodes;
};

// Returns each node's world transform (the transform from its local space to the model's
// space), indexed like ModelData::nodes. A node's world transform is its local transform
// followed by its parent's world transform, combined part by part as the scene does (see
// CombineTransforms in Scene/Components/Transform.h). Nodes not reachable from rootNodes get
// the identity.
//
// glTF defines a node's world transform as the product of matrices, so a model authored with a
// rotated node under a non-uniformly scaled one, which is sheared in glTF, is shown here
// without the shear. Such models are rare, and the engine's hierarchy never shears (see
// CombineTransforms for why).
std::vector<rtm::matrix3x4f> ComputeWorldTransforms(const ModelData& model);

// The value of an animation channel at time seconds, interpolated between its keys as glTF
// defines: linear (spherical for rotations), step, or cubic spline. Times before the first
// key or after the last take that key's value. Rotations are returned normalized, as a
// quaternion's x, y, z and w. The channel must have at least one key, and as many values as
// its keys need.
rtm::vector4f SampleAnimationChannel(const AnimationChannelData& channel, float time);

}
