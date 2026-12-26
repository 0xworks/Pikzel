#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/Image.h"
#include "Pikzel/Asset/LightType.h"

#include <rtm/types.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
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
   rtm::vector4f min = {};
   rtm::vector4f max = {};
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

// A material in the OpenPBR Surface model (v1.1.2,
// https://academysoftwarefoundation.github.io/OpenPBR/), as the importers convert it from
// glTF's metallic-roughness model (see docs/AssetImport.md for the mapping).
//
// Only the parameters the renderer implements are here: OpenPBR's base, specular, transmission,
// coat, fuzz, thin film, emission and geometry groups. Subsurface scattering, the transmission
// medium's scattering and dispersion are added when the renderer implements them (see
// docs/OpenPbrPlan.md). Each field is named after its
// OpenPBR parameter in camelCase, and has the specification's default; the ranges in the
// comments are the specification's too. Colors are linear (Rec.709 primaries).
//
// A texture multiplies the value it belongs to, or stands alone when there is none. Image
// references are indices into ModelData::images.
struct MaterialData {
   std::string name;

   // --- Base ---

   // base_weight, 0 to 1: scales the diffuse reflection and a metal's color. Darkens the
   // surface without changing its highlights.
   float baseWeight = 1.0f;
   // base_color, 0 to 1: the diffuse albedo of a dielectric, and a metal's reflectance seen
   // head-on.
   std::array<float, 3> baseColor = {0.8f, 0.8f, 0.8f};
   // base_metalness, 0 to 1: 0 for dielectrics (plastic, wood, stone), 1 for metals. Values
   // in between are only meant for blending at the edges between the two, such as rust.
   float baseMetalness = 0.0f;
   // base_diffuse_roughness, 0 to 1: 0 is Lambertian diffuse; higher values flatten it
   // towards the look of clay, plaster and the moon (energy-preserving Oren-Nayar).
   float baseDiffuseRoughness = 0.0f;
   // base_color in RGB and geometry_opacity in alpha (sRGB, so alpha is linear).
   std::optional<uint32_t> baseColorImage;
   // specular_roughness in green and base_metalness in blue, as glTF packs them (linear).
   std::optional<uint32_t> metalnessRoughnessImage;

   // --- Specular ---

   // specular_weight, 0 and up (usually 0 to 1): scales a dielectric's reflectance head-on,
   // through its index of refraction, and a metal's whole reflection.
   float specularWeight = 1.0f;
   // specular_color, 0 to 1: tints a dielectric's reflection, and a metal's reflection near
   // grazing angles (its edge tint).
   std::array<float, 3> specularColor = {1.0f, 1.0f, 1.0f};
   // specular_roughness, 0 to 1: perceptual roughness, 0 a mirror and 1 fully rough. The
   // microfacet distribution's alpha is its square.
   float specularRoughness = 0.3f;
   // specular_ior, above 0 (usually 1 to 3): a dielectric's index of refraction, which sets
   // how much it reflects head-on. 1.5 suits most dielectrics, giving 4%.
   float specularIor = 1.5f;
   // specular_weight in alpha (linear even in an sRGB image).
   std::optional<uint32_t> specularWeightImage;
   // specular_color in RGB (sRGB).
   std::optional<uint32_t> specularColorImage;
   // specular_roughness_anisotropy, 0 to 1: stretches the highlight along the surface's
   // tangent (geometry_tangent), as on brushed metal. 0 is isotropic.
   float specularRoughnessAnisotropy = 0.0f;
   // The direction of anisotropy, as glTF's KHR_materials_anisotropy packs it (linear): a unit
   // direction in tangent space in red and green (mapped from -1 to 1 into 0 to 1), which
   // replaces the mesh tangent, and a multiplier of specular_roughness_anisotropy in blue.
   std::optional<uint32_t> specularAnisotropyImage;

   // --- Transmission ---

   // transmission_weight, 0 to 1: how much of the dielectric's body lets light through, refracted,
   // rather than scattering it diffusely, as glass and water do. Metals are never transmissive.
   float transmissionWeight = 0.0f;
   // transmission_color, 0 to 1. With transmission_depth 0, a tint on the light passing through
   // the surface. Above 0, the color white light takes on after travelling that depth inside the
   // medium, which sets how strongly the medium absorbs each color (Beer-Lambert): a thin sliver
   // is nearly clear, a thick block deeply colored.
   std::array<float, 3> transmissionColor = {1.0f, 1.0f, 1.0f};
   // transmission_depth, 0 and up, in metres: the distance at which transmitted light has
   // transmission_color. 0 makes the color a tint rather than a medium. The OpenPBR specification
   // takes its lengths in centimetres unless told otherwise; the engine uses metres for every length
   // (see docs/OpenPbrPlan.md).
   float transmissionDepth = 0.0f;
   // transmission_weight in red (linear), as KHR_materials_transmission packs it.
   std::optional<uint32_t> transmissionWeightImage;

   // --- Thin film ---

   // thin_film_weight, 0 to 1: how much of the surface the iridescent film covers.
   float thinFilmWeight = 0.0f;
   // thin_film_thickness, 0 and up (usually 0 to 1), in micrometres, which OpenPBR uses for this
   // one length whatever the scene's units. The colors of the fringes depend on it.
   float thinFilmThickness = 0.5f;
   // thin_film_ior, above 0 (usually 1 to 3): the film's index of refraction.
   float thinFilmIor = 1.4f;
   // thin_film_weight in red (linear).
   std::optional<uint32_t> thinFilmWeightImage;
   // A map of the film's thickness in green (linear), from thinFilmThicknessMin at 0 to
   // thin_film_thickness at 1, as glTF's KHR_materials_iridescence maps it. The minimum is the
   // engine's addition: OpenPBR's thickness is a single value, which a map would scale from 0.
   std::optional<uint32_t> thinFilmThicknessImage;
   float thinFilmThicknessMin = 0.0f;

   // --- Coat ---

   // coat_weight, 0 to 1: how much of the surface the clear or tinted coat covers, such as
   // varnish or lacquer.
   float coatWeight = 0.0f;
   // coat_color, 0 to 1: the coat's tint, the square of its transmittance seen head-on, since
   // light under the coat passes through it twice. The coat's own reflection is not tinted.
   std::array<float, 3> coatColor = {1.0f, 1.0f, 1.0f};
   // coat_roughness, 0 to 1: perceptual roughness of the coat's surface.
   float coatRoughness = 0.0f;
   // coat_ior, above 0 (usually 1 to 3): the coat's index of refraction.
   float coatIor = 1.6f;
   // coat_darkening, 0 to 1: how much light reflected back down inside the coat darkens and
   // saturates the base, as varnish deepens the color of wood. 1 is physical; 0 keeps the
   // base's color as it is without the coat.
   float coatDarkening = 1.0f;
   // coat_weight in red (linear).
   std::optional<uint32_t> coatWeightImage;
   // coat_roughness in green (linear).
   std::optional<uint32_t> coatRoughnessImage;
   // geometry_coat_normal, as a tangent-space normal map (linear), with a scale on its tilt.
   // Without one the coat follows the mesh's own normals, not the base's normal map: a coat
   // is a smooth layer poured over a bumpy base.
   std::optional<uint32_t> coatNormalImage;
   float coatNormalScale = 1.0f;

   // --- Fuzz ---

   // fuzz_weight, 0 to 1: how much of the surface the layer of fibres or dust covers.
   float fuzzWeight = 0.0f;
   // fuzz_color, 0 to 1: the color of the light the fuzz reflects.
   std::array<float, 3> fuzzColor = {1.0f, 1.0f, 1.0f};
   // fuzz_roughness, 0 to 1: low for fibres standing up from the surface (velvet, a sheen at
   // grazing angles), high for round dust.
   float fuzzRoughness = 0.5f;
   // fuzz_color in RGB (sRGB).
   std::optional<uint32_t> fuzzColorImage;
   // fuzz_roughness in alpha (linear even in an sRGB image).
   std::optional<uint32_t> fuzzRoughnessImage;

   // --- Emission ---

   // emission_luminance, 0 and up, in nits (candela per square metre), the unit the
   // renderer's light and exposure use.
   float emissionLuminance = 0.0f;
   // emission_color, 0 and up: multiplies the luminance.
   std::array<float, 3> emissionColor = {1.0f, 1.0f, 1.0f};
   // emission_color in RGB (sRGB).
   std::optional<uint32_t> emissionColorImage;

   // --- Geometry ---

   // geometry_opacity, 0 to 1: how much of the surface is present. How it is used, blended,
   // cut out or ignored, is the alpha mode's choice.
   float geometryOpacity = 1.0f;
   // geometry_thin_walled: the surface is the boundary of a thin shell (a leaf, a soap
   // bubble, a window pane drawn as one face) rather than of a solid. Light passing through it is
   // not bent, and travels no distance inside, so it is tinted by transmission_color as it is.
   // Only transmission (and, later, subsurface scattering) depends on it.
   bool isThinWalled = false;
   // geometry_normal, as a tangent-space normal map (linear), with a scale on its tilt.
   std::optional<uint32_t> normalImage;
   float normalScale = 1.0f;
   // geometry_tangent, the direction anisotropy stretches the highlight in, as the mesh's
   // tangent turned about the normal by this angle, in radians, counterclockwise. OpenPBR takes
   // a tangent per point; a mesh's tangents and this rotation (and the direction in
   // specularAnisotropyImage) are how the engine supplies it, as glTF does.
   float tangentRotation = 0.0f;

   // --- Engine settings, outside OpenPBR ---

   // Ambient occlusion in red (linear): how much of the environment each point sees.
   std::optional<uint32_t> occlusionImage;
   float occlusionStrength = 1.0f;

   // The thickness of a transmissive solid, in metres in the mesh's own space, which a rasteriser
   // needs to know where refracted light leaves the object and how far it travelled inside.
   // OpenPBR has no thickness: it is defined for renderers that trace rays through the real
   // geometry. Like glTF's KHR_materials_volume, from which it is imported, it is a per-material
   // value, multiplied by its texture's green channel (linear). 0 refracts and absorbs nothing,
   // as for a thin-walled surface. Unused by thin-walled surfaces.
   float transmissionThickness = 0.0f;
   std::optional<uint32_t> transmissionThicknessImage;

   AlphaMode alphaMode = AlphaMode::Opaque;
   float alphaCutoff = 0.5f;

   // Double-sided surfaces are drawn from both sides (without back-face culling), with
   // their normals flipped on the back.
   bool isDoubleSided = false;
};

// The emission_luminance, in nits, that glTF's unitless emissive value of 1 becomes.
//
// glTF gives emission no unit: viewers show an emissive value of 1 as display white, whatever
// the lighting. OpenPBR's emission is a luminance, exposed like everything else, so a factor
// is needed. It is chosen so that an emissive value of 1 is display white at the engine's
// default exposure, EV100 15 (a sunny day), where white is 1.2 * 2^15 nits (see Exposure.h):
// imported models look as they do in other viewers in the default lighting. Under a darker
// exposure (an interior, night) they glow brighter than display white, as real lamps do.
// Physically, 39,000 nits is bright, like a fluorescent tube, so emitters authored as dim
// glows (a screen, an LED) come out brighter than they would be.
inline constexpr float GltfEmissionLuminance = 1.2f * 32768.0f;

// Sets material's emission from a glTF emissive value (emissiveFactor times
// KHR_materials_emissive_strength). The color is the value scaled so that its largest channel
// is 1, keeping emission_color within 0 to 1, and the luminance takes the rest, converted with
// GltfEmissionLuminance. A black value gives OpenPBR's defaults: no luminance, a white color.
void SetGltfEmission(MaterialData& material, const std::array<float, 3>& emissive);

// Whether a mesh drawn with material needs tangents: for a normal map, the coat's normal map,
// or anisotropy, which all work in the tangent frame. Importers generate tangents only for
// these meshes, since generating them is slow on large meshes.
bool NeedsTangents(const MaterialData& material);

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

// An image a model's materials use. Usually decoded by the importer, the model's own copy.
// But an image read from a file of its own may already be compiled into a texture asset (in a
// project, image files are texture sources, see AssetDatabase.h), and then the model refers to
// that texture rather than holding a second copy (see FindImageFileTexture).
struct ModelImage {
   // The name and color space are always set; the size and texels only when the image is the
   // model's own, without a sharedTexture.
   ImageData image;
   // The texture asset the image file was compiled into, when the model shares it.
   std::optional<AssetId> sharedTexture;
};

// Asked by an importer, for each image file a model's materials use, whether the file is
// already compiled into a texture the model can share. file is the image's absolute path, and
// colorSpace what the material slot needs. Returns the texture's id, in which case the importer
// does not decode the file, or nothing, in which case it does. Images embedded in the model
// file, or packed from several files, are never asked about.
using FindImageFileTexture = std::function<std::optional<AssetId>(const std::filesystem::path& file, ColorSpace colorSpace)>;

struct ModelData {
   std::vector<MeshVertex> vertices;
   std::vector<uint32_t> indices;
   // Empty if no mesh is skinned. Otherwise one per vertex, parallel to vertices, with
   // all-zero weights for the vertices of meshes that are not skinned.
   std::vector<SkinVertex> skinVertices;

   std::vector<MeshData> meshes;
   std::vector<MaterialData> materials;
   std::vector<ModelImage> images;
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
