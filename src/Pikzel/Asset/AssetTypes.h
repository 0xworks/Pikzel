#pragma once

#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Animation/BoneMask.h"
#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/Image.h"
#include "Pikzel/Asset/ModelData.h"
#include "Pikzel/Audio/AudioClip.h"
#include "Pikzel/Physics/CollisionMesh.h"
#include "Pikzel/Physics/RagdollDefinition.h"
#include "Pikzel/UI/Font.h"

#include <rtm/types.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// The runtime asset types: what the asset manager loads from compiled asset files, and
// what the renderer and scene consume.
//
// They differ from the importer's ModelData (ModelData.h) in one way that matters: a
// ModelData is one self-contained file's worth of data, whose parts refer to each other by
// index into its arrays, while each asset here stands alone and refers to other assets by
// AssetId. One glTF file becomes a ModelAsset (the node hierarchy), plus a MeshAsset per
// mesh, a MaterialAsset per material, a TextureAsset per image, a SkeletonAsset per
// skeleton and a ClipAsset per animation of each skeleton (see ModelSplitter.h).
// Splitting them lets assets be loaded, shared, replaced and unloaded independently: two
// materials using the same texture share one copy of it, and a material can later be
// edited or swapped without touching the meshes that use it.
namespace Pikzel {

enum class AssetType : uint8_t {
   Texture,
   Material,
   Mesh,
   Model,
   Environment,
   Skeleton,
   Clip,
   AnimationGraph,
   BoneMask,
   Ragdoll,
   Scene,
   Prefab,
   AudioClip,
   Font,
   CollisionMesh,
};

std::string_view GetAssetTypeName(AssetType type);

// An image, with its mip chain, in the form ImageData describes.
using TextureAsset = ImageData;

// Where a material's grid pattern is laid out.
enum class GridSpace : uint8_t {
   // Fixed in the world: objects move through the grid, and lines continue from one object to
   // the next, which helps judge distances when blocking out a level.
   World,
   // Fixed to the object, moving and turning with it. Cells are still measured in metres: the
   // object's scale does not stretch them.
   Object,
};

// A procedural grid drawn over a material's base color, for blocking out levels and prototyping:
// lines around cells of a set size, optionally finer lines within them, a faint checkerboard, and
// different tints for floors and walls. The pattern is projected along the three axes and
// blended by the surface's normal, so it needs no texture coordinates. See GridPattern.slang.
struct MaterialGrid {
   bool isEnabled = false;
   GridSpace space = GridSpace::World;
   // The size of a cell, in metres.
   float cellSize = 1.0f;
   // In metres.
   float lineWidth = 0.02f;
   std::array<float, 3> lineColor = {0.05f, 0.05f, 0.05f};
   // How many finer cells each cell is divided into along each side. 1 for no finer lines.
   uint32_t subdivisions = 4;
   // In metres.
   float secondaryLineWidth = 0.01f;
   // How strongly the finer lines show, 0 to 1.
   float secondaryStrength = 0.5f;
   // How much darker alternate cells are, 0 to 1.
   float checkerStrength = 0.1f;
   // Multiply the base color on surfaces facing up or down, and on the others.
   std::array<float, 3> floorColor = {1.0f, 1.0f, 1.0f};
   std::array<float, 3> wallColor = {0.8f, 0.8f, 0.8f};
   // At least 1: how sharply the pattern and the tints change between surfaces facing along
   // different axes. Higher confines the blend to surfaces near 45 degrees.
   float blendSharpness = 8.0f;

   bool operator==(const MaterialGrid&) const = default;
};

// An OpenPBR material, as MaterialData describes, but referring to its textures by AssetId
// rather than by index into a model's images.
struct MaterialAsset {
   std::string name;

   // Base.
   float baseWeight = 1.0f;
   std::array<float, 3> baseColor = {0.8f, 0.8f, 0.8f};
   float baseMetalness = 0.0f;
   float baseDiffuseRoughness = 0.0f;
   std::optional<AssetId> baseColorTexture;
   std::optional<AssetId> metalnessRoughnessTexture;

   // Specular.
   float specularWeight = 1.0f;
   std::array<float, 3> specularColor = {1.0f, 1.0f, 1.0f};
   float specularRoughness = 0.3f;
   float specularIor = 1.5f;
   std::optional<AssetId> specularWeightTexture;
   std::optional<AssetId> specularColorTexture;
   float specularRoughnessAnisotropy = 0.0f;
   std::optional<AssetId> specularAnisotropyTexture;

   // Transmission. The depth is in metres.
   float transmissionWeight = 0.0f;
   std::array<float, 3> transmissionColor = {1.0f, 1.0f, 1.0f};
   float transmissionDepth = 0.0f;
   std::optional<AssetId> transmissionWeightTexture;

   // Thin film.
   float thinFilmWeight = 0.0f;
   float thinFilmThickness = 0.5f;
   float thinFilmIor = 1.4f;
   std::optional<AssetId> thinFilmWeightTexture;
   std::optional<AssetId> thinFilmThicknessTexture;
   float thinFilmThicknessMin = 0.0f;

   // Coat.
   float coatWeight = 0.0f;
   std::array<float, 3> coatColor = {1.0f, 1.0f, 1.0f};
   float coatRoughness = 0.0f;
   float coatIor = 1.6f;
   float coatDarkening = 1.0f;
   std::optional<AssetId> coatWeightTexture;
   std::optional<AssetId> coatRoughnessTexture;
   std::optional<AssetId> coatNormalTexture;
   float coatNormalScale = 1.0f;

   // Fuzz.
   float fuzzWeight = 0.0f;
   std::array<float, 3> fuzzColor = {1.0f, 1.0f, 1.0f};
   float fuzzRoughness = 0.5f;
   std::optional<AssetId> fuzzColorTexture;
   std::optional<AssetId> fuzzRoughnessTexture;

   // Emission.
   float emissionLuminance = 0.0f;
   std::array<float, 3> emissionColor = {1.0f, 1.0f, 1.0f};
   std::optional<AssetId> emissionColorTexture;

   // Geometry.
   float geometryOpacity = 1.0f;
   bool isThinWalled = false;
   std::optional<AssetId> normalTexture;
   float normalScale = 1.0f;
   float tangentRotation = 0.0f;

   // Engine settings, outside OpenPBR.
   std::optional<AssetId> occlusionTexture;
   float occlusionStrength = 1.0f;
   // In metres, in the mesh's own space.
   float transmissionThickness = 0.0f;
   std::optional<AssetId> transmissionThicknessTexture;
   AlphaMode alphaMode = AlphaMode::Opaque;
   float alphaCutoff = 0.5f;
   bool isDoubleSided = false;
   MaterialGrid grid;

   bool operator==(const MaterialAsset&) const = default;
};

// glTF's default material, for submeshes that have none: white, fully metallic, fully rough,
// opaque and single-sided. It differs from a default-constructed MaterialAsset, which has
// OpenPBR's defaults (a light grey, fairly smooth dielectric).
MaterialAsset GetGltfDefaultMaterial();

// A simpler version of a submesh, to draw in its place where the difference is too small to see
// (see AddLevelsOfDetail in MeshOptimization.h): a range of the mesh's indices, which count from
// the submesh's own baseVertex, as it uses some of the same vertices.
struct MeshLod {
   uint32_t firstIndex = 0;
   uint32_t indexCount = 0;
   // How far its surface may be from the full one's, in the mesh's units.
   float error = 0.0f;
};

static_assert(sizeof(MeshLod) == 12);

// A run of a mesh's triangles drawn with one material. See SubmeshData.
struct MeshSubmesh {
   uint32_t firstIndex = 0;
   uint32_t indexCount = 0;
   uint32_t baseVertex = 0;
   uint32_t vertexCount = 0;
   // Empty means glTF's default material.
   std::optional<AssetId> material;
   // In the mesh's local space.
   BoundingBox bounds;
   // Levels of detail, each simpler and less exact than the last, without the submesh itself. lods
   // keep the surface's look. shadowLods keep only its shape, so they are simpler for the same
   // error, but their normals and texture coordinates mean nothing.
   std::vector<MeshLod> lods;
   std::vector<MeshLod> shadowLods;
};

// How a skinned mesh is bound to its skeleton. See SkinData, which this is made from.
//
// A skin belongs to its mesh, and refers to the skeleton it was bound to. Several meshes (a
// body, a head, clothing) can be bound to one skeleton, and so share one pose.
struct MeshSkin {
   AssetId skeleton;
   // The skeleton joint that each of the mesh's joint indices (SkinVertex::joints) means.
   std::vector<uint16_t> joints;
   // One per entry of joints: from the mesh's space to the joint's, in the bind pose.
   std::vector<rtm::matrix3x4f> inverseBindMatrices;
   // One per vertex of the mesh, parallel to MeshAsset::vertices.
   std::vector<SkinVertex> vertices;
};

// One mesh's geometry: its own vertices and indices, with submeshes as ranges of them.
//
// In ModelData all of a model's meshes share one vertex array and one index array, so
// that a renderer binds them once per model. Here each mesh has its own, so that it can be
// loaded and unloaded on its own and used by any number of models and scenes. The cost is
// one vertex and index buffer bind per mesh rather than per model, which is small next to
// the per-draw work, and which a renderer could recover by packing meshes into shared
// buffers when it uploads them.
struct MeshAsset {
   std::string name;
   std::vector<MeshVertex> vertices;
   std::vector<uint32_t> indices;
   std::vector<MeshSubmesh> submeshes;
   // In the bind pose, for a skinned mesh: once posed, its bounds follow its joints (see
   // SceneRenderer).
   BoundingBox bounds;
   // Empty for a mesh that is not skinned.
   std::optional<MeshSkin> skin;
};

// One node of a model's hierarchy. See NodeData.
struct ModelNode {
   std::string name;
   rtm::vqvf localTransform;
   std::optional<AssetId> mesh;
   // A light is a few numbers, so it is kept in the node rather than as an asset of its own.
   std::optional<LightData> light;
   // For a node placing a skinned mesh: the skeleton it is bound to, an index into
   // ModelAsset::skeletons.
   std::optional<uint32_t> skeleton;
   std::optional<uint32_t> parent;
   std::vector<uint32_t> children;
};

// A skeleton made from some of a model's nodes.
struct ModelSkeleton {
   AssetId skeleton;
   // The node each joint of the skeleton was made from, in joint order: jointNodes[0] is the
   // skeleton's root. These nodes are joints, not entities, when the model is placed in a
   // scene (see InstantiateModel).
   std::vector<uint32_t> jointNodes;
   // The clips the model's animations made for the skeleton, in the order of the animations.
   std::vector<AssetId> clips;
};

// A model's node hierarchy, referring to the meshes it places. This is what is added to a
// scene to place a model in it (see InstantiateModel); it holds no geometry itself.
struct ModelAsset {
   std::string name;
   std::vector<ModelNode> nodes;
   // The nodes with no parent: where traversal starts.
   std::vector<uint32_t> rootNodes;
   std::vector<ModelSkeleton> skeletons;
};

// A skeleton (see Animation/Skeleton.h) as an asset of its own. It is made when a model is
// imported, from the nodes its skins use, and is never imported or managed by hand.
struct SkeletonAsset {
   std::string name;
   Skeleton skeleton;
};

// An animation clip (see Animation/Clip.h) as an asset of its own. It is made when a model is
// imported, from one of its animations, for one skeleton, whose joint order it is stored in.
struct ClipAsset {
   std::string name;
   AssetId skeleton;
   Clip clip;
};

// An animation graph (see Animation/AnimationGraph.h) as an asset: compiled from a graph file
// (.pkgraph) by the asset compiler, so that a graph with errors is reported when it is
// compiled, rather than by every character that plays it. Its id is its graph file's.
struct AnimationGraphAsset {
   std::string name;
   // The skeleton the graph was authored against (AnimationGraphProperties::Skeleton), whose names
   // its IK nodes' joints are written in, or none. A graph plays on any skeleton: on another, its
   // joints are found through the joint map from this one (see ReferenceSkeleton in
   // Animation/Retarget.h).
   AssetId skeleton;
   CompiledAnimationGraph graph;
};

// A bone mask (see Animation/BoneMask.h) as an asset: compiled from a bone mask file
// (.pkmask, see BoneMaskFile.h), and used by the Layered Blend and Additive nodes of animation
// graphs. Its id is its file's.
struct BoneMaskAsset {
   std::string name;
   // The skeleton the mask was authored against, for tools. The mask names its joints, and can
   // be used on any skeleton with joints of those names.
   AssetId skeleton;
   BoneMask mask;
};

// A ragdoll (see Physics/RagdollDefinition.h) as an asset: compiled from a ragdoll file
// (.pkragdoll, see RagdollFile.h), and used by characters' Ragdoll components. Its id is its
// file's.
struct RagdollAsset {
   std::string name;
   // The skeleton the ragdoll was made from, for tools. The ragdoll names its joints, and can be
   // used on any skeleton with joints of those names.
   AssetId skeleton;
   RagdollDefinition ragdoll;
};

// The extension scene files are saved with (see Scene/SceneSerializer.h). It is what makes a file a
// scene source to the asset database, and how tools such as the editor recognise one.
inline constexpr std::string_view SceneFileExtension = ".pkscene";

// A scene as an asset: compiled from a scene file (.pkscene), and loaded by a game to play it. Its
// id is its file's.
//
// The compiled form is the scene file's text, unchanged, plus the assets it refers to. A scene file
// is already in the engine's own format, refers to assets by id, and imports nothing, so there is
// no expensive work for compiling to move out of loading; DeserializeScene reads the text as it
// would the file. What compiling adds is the dependency list, which needs the game's components to
// work out (see SceneDependencyReader in AssetDatabase.h): a loader or packager can find everything
// a scene needs without understanding a single component. A binary form, and data baked from the
// whole scene (navigation meshes, say), are what a compiled scene would add next.
struct SceneAsset {
   std::string name;
   // The scene file's text (see Scene/SceneSerializer.h).
   std::string text;
   // Every asset the scene's components refer to directly, sorted, without duplicates. Not what
   // those assets refer to in turn: a mesh's materials, or a material's textures, are found by
   // loading the mesh, as the renderer does.
   std::vector<AssetId> dependencies;
};

// The extension prefab files are saved with (see Scene/Prefab.h).
inline constexpr std::string_view PrefabFileExtension = ".pkprefab";

// A prefab as an asset: an entity hierarchy that scenes hold instances of (see Scene/Prefab.h),
// compiled from a prefab file (.pkprefab). Its id is its file's.
//
// A prefab file is a scene file with exactly one root entity, so the compiled form is the same as
// a scene's: the file's text, which DeserializeScene reads, and the assets it refers to. It is a
// type of its own, rather than a SceneAsset, so that tools can tell the two apart: a scene is
// opened or played, a prefab placed in a scene.
struct PrefabAsset {
   std::string name;
   // The prefab file's text, in the scene format.
   std::string text;
   // As for SceneAsset.
   std::vector<AssetId> dependencies;
};

// An HDR panorama that surrounds a scene: lights it, and is seen behind it. The renderer
// prepares it for image-based lighting when it is first used (see EnvironmentMaps), which
// needs the GPU, so the compiled asset holds the panorama itself rather than the prepared
// cube maps. A scene picks its environment with a SkyLight component.
struct EnvironmentAsset {
   std::string name;
   HdrImageData panorama;
};

// A recorded sound (see Audio/AudioClip.h) as an asset: decoded from a sound file (WAV, FLAC or
// MP3) by the asset compiler, at the mixer's rate, and played by AudioEmitter components. Its id is
// its file's. Called an audio clip, not a clip, to tell it from an animation clip (ClipAsset).
struct AudioClipAsset {
   std::string name;
   AudioClip clip;
};

// A font, compiled from a TrueType or OpenType file by the asset compiler into a signed distance
// field atlas and its glyphs' metrics (see UI/Font.h), for the UI to draw text with. Its id is its
// file's.
struct FontAsset {
   std::string name;
   Font font;
};

// A collision mesh (see Physics/CollisionMesh.h) as an asset: cooked from a model's mesh, or from
// the whole model, when the model is compiled (see CollisionCooking.h), and used by Colliders. It is
// apart from the MeshAsset so that a game running headlessly loads no vertices to draw, and one with
// no mesh colliders loads, and packages, no collision.
struct CollisionMeshAsset {
   std::string name;
   CollisionMesh mesh;
};

// The AssetType of each asset type, for code that is written once for all of them, such as
// AssetManager::Load<T>. Only the asset types have one, so using any other type with such
// code fails to compile.
template<typename T>
struct AssetTraits;

template<>
struct AssetTraits<TextureAsset> {
   static constexpr AssetType Type = AssetType::Texture;
};

template<>
struct AssetTraits<MaterialAsset> {
   static constexpr AssetType Type = AssetType::Material;
};

template<>
struct AssetTraits<MeshAsset> {
   static constexpr AssetType Type = AssetType::Mesh;
};

template<>
struct AssetTraits<ModelAsset> {
   static constexpr AssetType Type = AssetType::Model;
};

template<>
struct AssetTraits<EnvironmentAsset> {
   static constexpr AssetType Type = AssetType::Environment;
};

template<>
struct AssetTraits<SkeletonAsset> {
   static constexpr AssetType Type = AssetType::Skeleton;
};

template<>
struct AssetTraits<ClipAsset> {
   static constexpr AssetType Type = AssetType::Clip;
};

template<>
struct AssetTraits<AnimationGraphAsset> {
   static constexpr AssetType Type = AssetType::AnimationGraph;
};

template<>
struct AssetTraits<BoneMaskAsset> {
   static constexpr AssetType Type = AssetType::BoneMask;
};

template<>
struct AssetTraits<RagdollAsset> {
   static constexpr AssetType Type = AssetType::Ragdoll;
};

template<>
struct AssetTraits<SceneAsset> {
   static constexpr AssetType Type = AssetType::Scene;
};

template<>
struct AssetTraits<PrefabAsset> {
   static constexpr AssetType Type = AssetType::Prefab;
};

template<>
struct AssetTraits<AudioClipAsset> {
   static constexpr AssetType Type = AssetType::AudioClip;
};

template<>
struct AssetTraits<FontAsset> {
   static constexpr AssetType Type = AssetType::Font;
};

template<>
struct AssetTraits<CollisionMeshAsset> {
   static constexpr AssetType Type = AssetType::CollisionMesh;
};

}
