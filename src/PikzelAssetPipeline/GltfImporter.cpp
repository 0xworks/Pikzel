#include "PikzelAssetPipeline/GltfImporter.h"
#include "Pikzel/Asset/Tangents.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "PikzelAssetPipeline/ImageFile.h"

#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/types.hpp>

#include <rtm/matrix3x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <execution>
#include <format>
#include <limits>
#include <map>
#include <numbers>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace Pikzel {

namespace {

// Extensions the importer understands. A file that requires any other extension fails to
// parse, rather than being imported wrongly. A file may also use other extensions without
// requiring them, as optional enhancements that viewers may skip; the importer skips them
// and reports them (see ReportUnsupportedExtensions).
//  - KHR_mesh_quantization allows vertex attributes stored as integers. fastgltf's
//    accessor functions convert them, so nothing else is needed.
//  - KHR_texture_transform is parsed only so that its use can be reported more precisely
//    (see ImportTexture).
//  - KHR_materials_emissive_strength scales emission (see ImportMaterial).
//  - KHR_materials_specular sets a dielectric's specular weight and color (see ImportMaterial).
//  - KHR_materials_ior sets a dielectric's index of refraction (see ImportMaterial).
//  - KHR_lights_punctual adds directional, point and spot lights (see ImportLight).
constexpr auto s_SupportedExtensions = fastgltf::Extensions::KHR_mesh_quantization | fastgltf::Extensions::KHR_texture_transform | fastgltf::Extensions::KHR_materials_emissive_strength | fastgltf::Extensions::KHR_materials_specular | fastgltf::Extensions::KHR_materials_ior | fastgltf::Extensions::KHR_materials_clearcoat | fastgltf::Extensions::KHR_materials_sheen | fastgltf::Extensions::KHR_materials_anisotropy | fastgltf::Extensions::KHR_materials_iridescence | fastgltf::Extensions::KHR_materials_transmission | fastgltf::Extensions::KHR_materials_volume | fastgltf::Extensions::KHR_lights_punctual;


// State shared by the steps of one import.
struct ImportContext {
   const fastgltf::Asset& asset;
   ModelData& model;
   // The folder the glTF file is in, which external files' URIs are relative to.
   std::filesystem::path directory;
   // May be empty: then every image is decoded.
   const FindImageFileTexture& findTexture;

   // glTF image index -> index in ModelData::images. Only images that materials use are
   // imported, and each is decoded in the color space of its first use.
   std::map<std::size_t, uint32_t> imageIndices;
   std::vector<std::size_t> sourceImages; // ModelData::images index -> glTF image index

   // Features present in the file that the importer skips, reported once at the end.
   std::set<std::string> ignoredFeatures;
};


template<typename... Ts>
struct Overloaded : Ts... {
   using Ts::operator()...;
};


// The file that data (a buffer's or an image's) is read from, when it is an external file
// rather than embedded in the glTF file (a data URI, or part of a .glb's buffer).
std::optional<std::filesystem::path>
GetExternalFile(const std::filesystem::path& directory, const fastgltf::DataSource& source) {
   if (const auto* uri = std::get_if<fastgltf::sources::URI>(&source); uri != nullptr && uri->uri->isLocalPath()) {
      return std::filesystem::absolute(directory / uri->uri->fspath()).lexically_normal();
   }
   return std::nullopt;
}


uint32_t
ToUint32(const std::size_t value, const std::string_view what) {
   if (value > std::numeric_limits<uint32_t>::max()) {
      throw std::runtime_error(std::format("Too many {} ({})", what, value));
   }
   return static_cast<uint32_t>(value);
}


const fastgltf::Accessor*
FindAccessor(const fastgltf::Asset& asset, const fastgltf::Primitive& primitive, const std::string_view attribute) {
   const auto it = primitive.findAttribute(attribute);
   return it != primitive.attributes.end() ? &asset.accessors[it->accessorIndex] : nullptr;
}


// Converts strips and fans to lists, so that every submesh is drawn the same way.
std::vector<uint32_t>
ToTriangleList(const std::vector<uint32_t>& indices, const fastgltf::PrimitiveType type) {
   if (type == fastgltf::PrimitiveType::Triangles) {
      return indices;
   }

   std::vector<uint32_t> list;
   if (indices.size() >= 3) {
      list.reserve((indices.size() - 2) * 3);
   }
   for (std::size_t i = 0; i + 2 < indices.size(); ++i) {
      if (type == fastgltf::PrimitiveType::TriangleStrip) {
         // Each triangle in a strip reuses the previous two vertices. Every other one has
         // its first two swapped, so that all keep the same winding (facing).
         if (i % 2 == 0) {
            list.insert(list.end(), {indices[i], indices[i + 1], indices[i + 2]});
         } else {
            list.insert(list.end(), {indices[i + 1], indices[i], indices[i + 2]});
         }
      } else {
         // A fan shares its first vertex between every triangle.
         list.insert(list.end(), {indices[0], indices[i + 1], indices[i + 2]});
      }
   }
   return list;
}


// Gives each triangle its own three vertices, all with the triangle's face normal. Shared
// vertices cannot be used, because a vertex where triangles meet needs a different normal
// for each of them. Skinning data, if there is any, is copied along with each vertex.
void
GenerateFlatNormals(std::vector<MeshVertex>& vertices, std::vector<SkinVertex>& skinVertices, std::vector<uint32_t>& indices) {
   std::vector<MeshVertex> flatVertices;
   flatVertices.reserve(indices.size());
   if (!skinVertices.empty()) {
      std::vector<SkinVertex> flatSkinVertices;
      flatSkinVertices.reserve(indices.size() - indices.size() % 3);
      for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
         flatSkinVertices.insert(flatSkinVertices.end(), {skinVertices[indices[i]], skinVertices[indices[i + 1]], skinVertices[indices[i + 2]]});
      }
      skinVertices = std::move(flatSkinVertices);
   }
   for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
      MeshVertex corners[3] = {vertices[indices[i]], vertices[indices[i + 1]], vertices[indices[i + 2]]};
      const auto p0 = rtm::vector_load3(corners[0].position.data());
      const auto p1 = rtm::vector_load3(corners[1].position.data());
      const auto p2 = rtm::vector_load3(corners[2].position.data());
      // Counter-clockwise vertices are front-facing, so (p1 - p0) x (p2 - p0) points out of
      // the front face. Degenerate triangles have no direction; they get an arbitrary one,
      // which is harmless because they cover no pixels.
      const auto cross = rtm::vector_cross3(rtm::vector_sub(p1, p0), rtm::vector_sub(p2, p0));
      const float length = rtm::vector_length3(cross);
      const auto normal = length > 0.0f ? rtm::vector_div(cross, rtm::vector_set(length)) : rtm::vector_set(0.0f, 1.0f, 0.0f);
      for (MeshVertex& corner : corners) {
         rtm::vector_store3(normal, corner.normal.data());
         flatVertices.push_back(corner);
      }
   }
   vertices = std::move(flatVertices);
   indices.resize(vertices.size());
   for (std::size_t i = 0; i < indices.size(); ++i) {
      indices[i] = static_cast<uint32_t>(i);
   }
}


// Reads a primitive's joints and weights (JOINTS_0 and WEIGHTS_0) into skinVertices, one per
// vertex. Weights are scaled to sum to 1, as glTF requires but exporters do not always
// manage, and a joint with no weight is set to 0, so that every joint index means something.
// A vertex with no weight at all is bound wholly to the skin's first joint.
void
ImportSkinVertices(ImportContext& context, const fastgltf::Primitive& primitive, const std::string& meshName, std::vector<SkinVertex>& skinVertices) {
   const fastgltf::Asset& asset = context.asset;
   const fastgltf::Accessor* joints = FindAccessor(asset, primitive, "JOINTS_0");
   const fastgltf::Accessor* weights = FindAccessor(asset, primitive, "WEIGHTS_0");
   if (!joints || !weights) {
      // Part of a skinned mesh, but not bound to any joint itself: it follows the first.
      context.ignoredFeatures.insert("skinned mesh primitives without joints and weights (bound to the first joint)");
      for (SkinVertex& vertex : skinVertices) {
         vertex = {.weights = {1.0f, 0.0f, 0.0f, 0.0f}};
      }
      return;
   }
   if (joints->count != skinVertices.size() || weights->count != skinVertices.size()) {
      throw std::runtime_error(std::format("Mesh '{}' has {} JOINTS_0 and {} WEIGHTS_0 values for {} positions", meshName, joints->count, weights->count, skinVertices.size()));
   }
   if (FindAccessor(asset, primitive, "JOINTS_1")) {
      context.ignoredFeatures.insert("more than four joints per vertex (JOINTS_1)");
   }

   // Joints are stored as 8 or 16-bit integers, weights as floats or normalised integers;
   // fastgltf converts them to the types asked for.
   fastgltf::iterateAccessorWithIndex<fastgltf::math::u16vec4>(asset, *joints, [&](const fastgltf::math::u16vec4& j, const std::size_t i) {
      skinVertices[i].joints = {j.x(), j.y(), j.z(), j.w()};
   });
   fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec4>(asset, *weights, [&](const fastgltf::math::fvec4& w, const std::size_t i) {
      skinVertices[i].weights = {w.x(), w.y(), w.z(), w.w()};
   });

   for (SkinVertex& vertex : skinVertices) {
      float sum = 0.0f;
      for (std::size_t k = 0; k < 4; ++k) {
         vertex.weights[k] = std::max(vertex.weights[k], 0.0f);
         if (vertex.weights[k] == 0.0f) {
            vertex.joints[k] = 0;
         }
         sum += vertex.weights[k];
      }
      if (sum > 0.0f) {
         for (float& weight : vertex.weights) {
            weight /= sum;
         }
      } else {
         vertex = {.weights = {1.0f, 0.0f, 0.0f, 0.0f}};
      }
   }
}


void
ImportPrimitive(ImportContext& context, const fastgltf::Primitive& primitive, MeshData& mesh) {
   ModelData& model = context.model;
   const fastgltf::Asset& asset = context.asset;

   if (primitive.type == fastgltf::PrimitiveType::Points || primitive.type == fastgltf::PrimitiveType::Lines || primitive.type == fastgltf::PrimitiveType::LineLoop || primitive.type == fastgltf::PrimitiveType::LineStrip) {
      context.ignoredFeatures.insert("point and line primitives");
      return;
   }

   const fastgltf::Accessor* positions = FindAccessor(asset, primitive, "POSITION");
   if (!positions) {
      // The specification allows this (for extensions to fill in), but there is nothing
      // to draw.
      context.ignoredFeatures.insert("primitives without positions");
      return;
   }

   std::vector<MeshVertex> vertices(positions->count);
   fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec3>(asset, *positions, [&](const fastgltf::math::fvec3& p, const std::size_t i) {
      vertices[i].position = {p.x(), p.y(), p.z()};
   });

   // Every attribute of a primitive must have the same count as its positions.
   const auto checkCount = [&](const fastgltf::Accessor& accessor, const std::string_view attribute) {
      if (accessor.count != vertices.size()) {
         throw std::runtime_error(std::format("Mesh '{}' has {} {} values for {} positions", mesh.name, accessor.count, attribute, vertices.size()));
      }
   };

   const fastgltf::Accessor* normals = FindAccessor(asset, primitive, "NORMAL");
   if (normals) {
      checkCount(*normals, "NORMAL");
      fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec3>(asset, *normals, [&](const fastgltf::math::fvec3& n, const std::size_t i) {
         vertices[i].normal = {n.x(), n.y(), n.z()};
      });
   }

   // Texture coordinates may be stored as normalised integers (KHR_mesh_quantization);
   // fastgltf converts them to floats.
   const fastgltf::Accessor* uvs = FindAccessor(asset, primitive, "TEXCOORD_0");
   if (uvs) {
      checkCount(*uvs, "TEXCOORD_0");
      fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec2>(asset, *uvs, [&](const fastgltf::math::fvec2& uv, const std::size_t i) {
         vertices[i].uv = {uv.x(), uv.y()};
      });
   }

   const fastgltf::Accessor* tangents = FindAccessor(asset, primitive, "TANGENT");
   if (tangents) {
      checkCount(*tangents, "TANGENT");
      fastgltf::iterateAccessorWithIndex<fastgltf::math::fvec4>(asset, *tangents, [&](const fastgltf::math::fvec4& t, const std::size_t i) {
         vertices[i].tangent = {t.x(), t.y(), t.z(), t.w()};
      });
   }

   // Every primitive of a skinned mesh gets skinning data, so that the mesh's vertices are
   // all skinned the same way.
   std::vector<SkinVertex> skinVertices;
   if (mesh.isSkinned) {
      skinVertices.resize(vertices.size());
      ImportSkinVertices(context, primitive, mesh.name, skinVertices);
   }

   if (FindAccessor(asset, primitive, "COLOR_0")) {
      context.ignoredFeatures.insert("vertex colors");
   }
   if (!primitive.targets.empty()) {
      context.ignoredFeatures.insert("morph targets");
   }

   // The parser is asked to generate indices for primitives without them, so there is
   // always an index accessor.
   if (!primitive.indicesAccessor) {
      throw std::runtime_error(std::format("Mesh '{}' has a primitive without indices", mesh.name));
   }
   const fastgltf::Accessor& indexAccessor = asset.accessors[*primitive.indicesAccessor];
   std::vector<uint32_t> indices(indexAccessor.count);
   fastgltf::copyFromAccessor<uint32_t>(asset, indexAccessor, indices.data());
   for (const uint32_t index : indices) {
      if (index >= vertices.size()) {
         throw std::runtime_error(std::format("Mesh '{}' has index {}, but only {} vertices", mesh.name, index, vertices.size()));
      }
   }
   indices = ToTriangleList(indices, primitive.type);
   indices.resize(indices.size() - indices.size() % 3);

   if (!normals) {
      GenerateFlatNormals(vertices, skinVertices, indices);
   }

   // Tangents are needed by normal maps and anisotropy. They are generated for every primitive
   // with texture coordinates, not only those whose imported material uses them: a material
   // that does can be assigned later, and the vertex has room for a tangent either way. glTF
   // says tangents in the file must be used as they are, even when normals were generated.
   if (!tangents) {
      if (uvs) {
         GenerateTangents(vertices, skinVertices, indices);
      } else if (primitive.materialIndex && *primitive.materialIndex < context.model.materials.size() && NeedsTangents(context.model.materials[*primitive.materialIndex])) {
         context.ignoredFeatures.insert("normal maps on primitives without texture coordinates");
      }
   }

   SubmeshData submesh;
   submesh.firstIndex = ToUint32(context.model.indices.size(), "indices");
   submesh.indexCount = ToUint32(indices.size(), "indices");
   submesh.baseVertex = ToUint32(context.model.vertices.size(), "vertices");
   submesh.vertexCount = ToUint32(vertices.size(), "vertices");
   if (primitive.materialIndex) {
      submesh.material = ToUint32(*primitive.materialIndex, "materials");
   }

   // Bounds are computed from the vertices rather than taken from the accessor's min and
   // max, which are only required for positions and are not always accurate.
   auto boundsMin = rtm::vector_set(std::numeric_limits<float>::max());
   auto boundsMax = rtm::vector_set(std::numeric_limits<float>::lowest());
   for (const MeshVertex& vertex : vertices) {
      const auto position = rtm::vector_load3(vertex.position.data());
      boundsMin = rtm::vector_min(boundsMin, position);
      boundsMax = rtm::vector_max(boundsMax, position);
   }
   submesh.bounds = {boundsMin, boundsMax};

   // ModelData::skinVertices is either empty or parallel to vertices: it is started when the
   // first skinned mesh arrives, with unskinned (zero-weight) entries for the vertices before
   // it, and from then on every primitive adds to both.
   if (!skinVertices.empty() || !model.skinVertices.empty()) {
      model.skinVertices.resize(model.vertices.size());
      if (skinVertices.empty()) {
         skinVertices.resize(vertices.size());
      }
      model.skinVertices.insert(model.skinVertices.end(), skinVertices.begin(), skinVertices.end());
   }
   model.vertices.insert(model.vertices.end(), vertices.begin(), vertices.end());
   model.indices.insert(model.indices.end(), indices.begin(), indices.end());
   mesh.submeshes.push_back(submesh);
}


MeshData
ImportMesh(ImportContext& context, const fastgltf::Mesh& gltfMesh) {
   MeshData mesh;
   mesh.name = gltfMesh.name;
   mesh.isSkinned = std::ranges::any_of(gltfMesh.primitives, [&](const fastgltf::Primitive& primitive) {
      return FindAccessor(context.asset, primitive, "JOINTS_0") != nullptr;
   });
   for (const fastgltf::Primitive& primitive : gltfMesh.primitives) {
      ImportPrimitive(context, primitive, mesh);
   }

   if (mesh.submeshes.empty()) {
      mesh.bounds = {rtm::vector_zero(), rtm::vector_zero()};
   } else {
      mesh.bounds = mesh.submeshes.front().bounds;
      for (const SubmeshData& submesh : mesh.submeshes) {
         mesh.bounds.min = rtm::vector_min(mesh.bounds.min, submesh.bounds.min);
         mesh.bounds.max = rtm::vector_max(mesh.bounds.max, submesh.bounds.max);
      }
   }
   return mesh;
}


// Resolves a material's texture reference to an image in ModelData::images, adding the
// image (still to be decoded) the first time it is used.
std::optional<uint32_t>
ImportTexture(ImportContext& context, const fastgltf::TextureInfo& textureInfo, const ColorSpace colorSpace) {
   const fastgltf::Texture& texture = context.asset.textures[textureInfo.textureIndex];

   if (textureInfo.texCoordIndex != 0) {
      context.ignoredFeatures.insert("texture coordinate sets other than the first");
   }
   if (textureInfo.transform) {
      context.ignoredFeatures.insert("texture transforms (KHR_texture_transform)");
   }
   // Every texture is sampled with the same repeating, filtered sampler, which is also
   // glTF's default.
   if (texture.samplerIndex) {
      const fastgltf::Sampler& sampler = context.asset.samplers[*texture.samplerIndex];
      if (sampler.wrapS != fastgltf::Wrap::Repeat || sampler.wrapT != fastgltf::Wrap::Repeat || sampler.magFilter == fastgltf::Filter::Nearest) {
         context.ignoredFeatures.insert("texture sampler settings");
      }
   }

   if (!texture.imageIndex) {
      return std::nullopt;
   }
   const std::size_t gltfImage = *texture.imageIndex;
   if (const auto it = context.imageIndices.find(gltfImage); it != context.imageIndices.end()) {
      const ImageData& image = context.model.images[it->second].image;
      if (image.colorSpace != colorSpace) {
         PKZL_CORE_LOG_WARN("Image '{}' is used both as color (sRGB) and as data (linear). It is imported as {}.", image.name, image.colorSpace == ColorSpace::Srgb ? "sRGB" : "linear");
      }
      return it->second;
   }

   const uint32_t index = ToUint32(context.model.images.size(), "images");
   ModelImage& image = context.model.images.emplace_back();
   image.image.name = context.asset.images[gltfImage].name;
   if (image.image.name.empty()) {
      image.image.name = std::format("image {}", gltfImage);
   }
   image.image.colorSpace = colorSpace;
   if (context.findTexture) {
      if (const std::optional<std::filesystem::path> file = GetExternalFile(context.directory, context.asset.images[gltfImage].data)) {
         image.sharedTexture = context.findTexture(*file, colorSpace);
      }
   }
   context.imageIndices.emplace(gltfImage, index);
   context.sourceImages.push_back(gltfImage);
   return index;
}


// KHR_materials_clearcoat: OpenPBR's coat, with its weight in the red channel of its texture
// and its roughness in the green channel of its own (often one image). glTF's coat has a fixed
// index of refraction of 1.5, no tint, and no darkening of the base, so coat_darkening is 0
// to match other glTF viewers (OpenPBR's default, used for materials made in the editor, is 1).
// Without its own normal map, glTF's coat is smooth over the base's bumps, which is what an
// OpenPBR coat without geometry_coat_normal does too.
void
ImportClearcoat(ImportContext& context, const fastgltf::Material& gltfMaterial, MaterialData& material) {
   if (!gltfMaterial.clearcoat) {
      return;
   }
   const fastgltf::MaterialClearcoat& clearcoat = *gltfMaterial.clearcoat;
   material.coatWeight = clearcoat.clearcoatFactor;
   material.coatRoughness = clearcoat.clearcoatRoughnessFactor;
   material.coatIor = 1.5f;
   material.coatDarkening = 0.0f;
   if (clearcoat.clearcoatTexture) {
      material.coatWeightImage = ImportTexture(context, *clearcoat.clearcoatTexture, ColorSpace::Linear);
   }
   if (clearcoat.clearcoatRoughnessTexture) {
      material.coatRoughnessImage = ImportTexture(context, *clearcoat.clearcoatRoughnessTexture, ColorSpace::Linear);
   }
   if (clearcoat.clearcoatNormalTexture) {
      material.coatNormalImage = ImportTexture(context, *clearcoat.clearcoatNormalTexture, ColorSpace::Linear);
      material.coatNormalScale = clearcoat.clearcoatNormalTexture->scale;
   }
}


// KHR_materials_sheen: OpenPBR's fuzz, approximately. glTF's sheen is a colored lobe (the
// "Charlie" sheen of Estevez and Kulla 2017) with no weight of its own: a black sheen color
// means none. Its strongest channel becomes fuzz_weight, and the color, scaled to a peak of 1,
// fuzz_color, so that the base is dimmed by as much as glTF dims it (the sheen's albedo times
// its strongest channel). A sheen color texture tints fuzz_color, so where it is dark the fuzz is
// darker but still covers the base. The roughness carries over as it is: in both, low is fibres
// standing up from the surface and high is a dusty look, though the lobes' shapes differ.
// Color and roughness are often packed in one image, roughness in alpha, so both are imported as
// sRGB, which leaves alpha linear (as for KHR_materials_specular).
void
ImportSheen(ImportContext& context, const fastgltf::Material& gltfMaterial, MaterialData& material) {
   if (!gltfMaterial.sheen) {
      return;
   }
   const fastgltf::MaterialSheen& sheen = *gltfMaterial.sheen;
   const auto& color = sheen.sheenColorFactor;
   const float peak = std::max({color.x(), color.y(), color.z()});
   if (!(peak > 0.0f)) {
      return;
   }
   material.fuzzWeight = std::min(peak, 1.0f);
   material.fuzzColor = {color.x() / peak, color.y() / peak, color.z() / peak};
   material.fuzzRoughness = sheen.sheenRoughnessFactor;
   if (sheen.sheenColorTexture) {
      material.fuzzColorImage = ImportTexture(context, *sheen.sheenColorTexture, ColorSpace::Srgb);
   }
   if (sheen.sheenRoughnessTexture) {
      material.fuzzRoughnessImage = ImportTexture(context, *sheen.sheenRoughnessTexture, ColorSpace::Srgb);
   }
}


// KHR_materials_anisotropy: OpenPBR's specular_roughness_anisotropy, and the direction of the
// tangent it stretches along.
//
// The two models stretch the highlight differently. glTF keeps alpha across the tangent and
// widens it along the tangent towards 1 by the strength s: alpha_t = lerp(alpha, 1, s^2),
// alpha_b = alpha. OpenPBR keeps the mean of the two squared, and narrows one against the other
// by the anisotropy a: alpha_b = (1 - a) alpha_t, with alpha_t^2 + alpha_b^2 = 2 r^4. Both of
// glTF's alphas are matched by choosing a, and a new roughness r:
//
//    a = 1 - alpha_b / alpha_t,    r^4 = (alpha_t^2 + alpha_b^2) / 2
//
// This is exact for the factors. A roughness texture still multiplies the new roughness, and the
// anisotropy texture's strength (blue) multiplies a rather than s, which approximates glTF where
// they vary. The rotation turns the mesh's tangent counterclockwise in both.
void
ImportAnisotropy(ImportContext& context, const fastgltf::Material& gltfMaterial, MaterialData& material) {
   if (!gltfMaterial.anisotropy) {
      return;
   }
   const fastgltf::MaterialAnisotropy& anisotropy = *gltfMaterial.anisotropy;
   const float strength = std::clamp(static_cast<float>(anisotropy.anisotropyStrength), 0.0f, 1.0f);
   if (strength <= 0.0f) {
      return;
   }
   const float alpha = material.specularRoughness * material.specularRoughness;
   const float alphaT = std::lerp(alpha, 1.0f, strength * strength);
   const float alphaB = alpha;
   material.specularRoughnessAnisotropy = 1.0f - alphaB / alphaT;
   material.specularRoughness = std::min(std::sqrt(std::sqrt(0.5f * (alphaT * alphaT + alphaB * alphaB))), 1.0f);
   material.tangentRotation = anisotropy.anisotropyRotation;
   if (anisotropy.anisotropyTexture) {
      material.specularAnisotropyImage = ImportTexture(context, *anisotropy.anisotropyTexture, ColorSpace::Linear);
   }
}


// KHR_materials_iridescence: OpenPBR's thin film. glTF gives thicknesses in nanometres, OpenPBR
// in micrometres. glTF's thickness texture (green) runs from a minimum thickness to the maximum,
// which becomes thin_film_thickness, as the maximum is the thickness where there is no texture.
void
ImportIridescence(ImportContext& context, const fastgltf::Material& gltfMaterial, MaterialData& material) {
   if (!gltfMaterial.iridescence) {
      return;
   }
   constexpr float s_MicrometresPerNanometre = 1e-3f;
   const fastgltf::MaterialIridescence& iridescence = *gltfMaterial.iridescence;
   material.thinFilmWeight = iridescence.iridescenceFactor;
   material.thinFilmIor = iridescence.iridescenceIor;
   material.thinFilmThickness = iridescence.iridescenceThicknessMaximum * s_MicrometresPerNanometre;
   if (iridescence.iridescenceTexture) {
      material.thinFilmWeightImage = ImportTexture(context, *iridescence.iridescenceTexture, ColorSpace::Linear);
   }
   if (iridescence.iridescenceThicknessTexture) {
      material.thinFilmThicknessImage = ImportTexture(context, *iridescence.iridescenceThicknessTexture, ColorSpace::Linear);
      material.thinFilmThicknessMin = iridescence.iridescenceThicknessMinimum * s_MicrometresPerNanometre;
   }
}


// KHR_materials_transmission and KHR_materials_volume: OpenPBR's transmission, and the engine's
// thickness. Must run after the base color is imported.
//
//  - transmissionFactor and its texture's red channel are transmission_weight.
//  - Without a volume, or with a thicknessFactor of 0, glTF treats the surface as thin-walled.
//  - With one, the thickness (its factor and its texture's green channel, in the mesh's own space)
//    becomes the engine's, since OpenPBR has none. The attenuation distance and color are
//    transmission_depth and transmission_color, which have the same meaning (the color white light
//    has after that distance). glTF's default distance, infinity, absorbs nothing, which OpenPBR
//    says with a depth of 0 and a white color.
//  - glTF tints transmitted light by the base color as well, and OpenPBR does not: its base_color
//    is the diffuse body's color, which transmission replaces. So the base color factor is folded
//    into transmission_color. That is exact where transmission_color is a tint (thin-walled, or
//    no absorption). With absorption as well, OpenPBR cannot express both: the two colors are
//    multiplied, so the base color becomes part of the medium's absorption, weaker than glTF's tint
//    in thin parts and stronger in thick ones. That case is logged.
//    The base color texture is not folded in: OpenPBR has no texture for transmission_color.
void
ImportTransmission(ImportContext& context, const fastgltf::Material& gltfMaterial, MaterialData& material) {
   if (!gltfMaterial.transmission) {
      return;
   }
   const fastgltf::MaterialTransmission& transmission = *gltfMaterial.transmission;
   material.transmissionWeight = std::clamp(static_cast<float>(transmission.transmissionFactor), 0.0f, 1.0f);
   if (transmission.transmissionTexture) {
      material.transmissionWeightImage = ImportTexture(context, *transmission.transmissionTexture, ColorSpace::Linear);
   }

   const fastgltf::MaterialVolume* volume = gltfMaterial.volume ? &*gltfMaterial.volume : nullptr;
   material.isThinWalled = volume == nullptr || !(volume->thicknessFactor > 0.0f);
   if (!material.isThinWalled) {
      material.transmissionThickness = volume->thicknessFactor;
      if (volume->thicknessTexture) {
         material.transmissionThicknessImage = ImportTexture(context, *volume->thicknessTexture, ColorSpace::Linear);
      }
      if (std::isfinite(volume->attenuationDistance) && volume->attenuationDistance > 0.0f) {
         const auto& color = volume->attenuationColor;
         material.transmissionDepth = volume->attenuationDistance;
         material.transmissionColor = {std::clamp(color.x(), 0.0f, 1.0f), std::clamp(color.y(), 0.0f, 1.0f), std::clamp(color.z(), 0.0f, 1.0f)};
      }
   }

   const auto& baseColor = material.baseColor;
   if (material.transmissionDepth > 0.0f && baseColor != std::array{1.0f, 1.0f, 1.0f}) {
      PKZL_CORE_LOG_WARN("Material '{}' has a base color and an attenuation color; OpenPBR's transmission has one color, so the base color is absorbed by the medium rather than tinting its surface.", material.name);
   }
   for (std::size_t i = 0; i < 3; ++i) {
      material.transmissionColor[i] *= baseColor[i];
   }
}


// Converts a glTF material into an OpenPBR one (see docs/AssetImport.md for the mapping and
// where it is approximate). glTF's metallic-roughness model is a subset of OpenPBR's base and
// specular layers, with the same meaning for most of its values: base color, metalness and
// perceptual roughness carry over as they are, and so do the index of refraction and the
// specular weight and color of the extensions.
MaterialData
ImportMaterial(ImportContext& context, const fastgltf::Material& gltfMaterial) {
   MaterialData material;
   material.name = gltfMaterial.name;

   // The base color's alpha is OpenPBR's geometry opacity. The texture keeps them together,
   // and the renderer reads each from its channels.
   const auto& pbr = gltfMaterial.pbrData;
   material.baseColor = {pbr.baseColorFactor.x(), pbr.baseColorFactor.y(), pbr.baseColorFactor.z()};
   material.geometryOpacity = pbr.baseColorFactor.w();
   if (pbr.baseColorTexture) {
      material.baseColorImage = ImportTexture(context, *pbr.baseColorTexture, ColorSpace::Srgb);
   }

   material.baseMetalness = pbr.metallicFactor;
   material.specularRoughness = pbr.roughnessFactor;
   if (pbr.metallicRoughnessTexture) {
      material.metalnessRoughnessImage = ImportTexture(context, *pbr.metallicRoughnessTexture, ColorSpace::Linear);
   }

   if (gltfMaterial.normalTexture) {
      material.normalImage = ImportTexture(context, *gltfMaterial.normalTexture, ColorSpace::Linear);
      material.normalScale = gltfMaterial.normalTexture->scale;
   }
   if (gltfMaterial.occlusionTexture) {
      material.occlusionImage = ImportTexture(context, *gltfMaterial.occlusionTexture, ColorSpace::Linear);
      material.occlusionStrength = gltfMaterial.occlusionTexture->strength;
   }

   // KHR_materials_emissive_strength allows emission brighter than 1, by scaling the
   // factor. Together they are glTF's unitless emission, converted to nits.
   const float emissiveStrength = gltfMaterial.emissiveStrength;
   SetGltfEmission(material, {gltfMaterial.emissiveFactor.x() * emissiveStrength, gltfMaterial.emissiveFactor.y() * emissiveStrength, gltfMaterial.emissiveFactor.z() * emissiveStrength});
   if (gltfMaterial.emissiveTexture) {
      material.emissionColorImage = ImportTexture(context, *gltfMaterial.emissiveTexture, ColorSpace::Srgb);
   }

   // KHR_materials_ior. glTF's default, without the extension, is 1.5, as OpenPBR's is.
   material.specularIor = gltfMaterial.ior;

   // KHR_materials_specular. The weight is read from the alpha channel of its texture and
   // the color from the RGB channels of its own, and the two are often one image. Both are
   // imported as sRGB: the color must be, and sRGB formats leave alpha linear, so the weight
   // reads the same either way. Importing them alike avoids warning about one image used
   // in two color spaces.
   //
   // glTF allows a specular color above 1, to make up for a dark texture; OpenPBR limits it
   // to 1, so it is clamped.
   if (gltfMaterial.specular) {
      const fastgltf::MaterialSpecular& specular = *gltfMaterial.specular;
      material.specularWeight = specular.specularFactor;
      const auto& color = specular.specularColorFactor;
      material.specularColor = {std::min(color.x(), 1.0f), std::min(color.y(), 1.0f), std::min(color.z(), 1.0f)};
      if (specular.specularTexture) {
         material.specularWeightImage = ImportTexture(context, *specular.specularTexture, ColorSpace::Srgb);
      }
      if (specular.specularColorTexture) {
         material.specularColorImage = ImportTexture(context, *specular.specularColorTexture, ColorSpace::Srgb);
      }
   }

   ImportClearcoat(context, gltfMaterial, material);
   ImportSheen(context, gltfMaterial, material);
   ImportAnisotropy(context, gltfMaterial, material);
   ImportIridescence(context, gltfMaterial, material);
   ImportTransmission(context, gltfMaterial, material);

   switch (gltfMaterial.alphaMode) {
      case fastgltf::AlphaMode::Opaque:
         material.alphaMode = AlphaMode::Opaque;
         break;
      case fastgltf::AlphaMode::Mask:
         material.alphaMode = AlphaMode::Mask;
         break;
      case fastgltf::AlphaMode::Blend:
         material.alphaMode = AlphaMode::Blend;
         break;
   }
   material.alphaCutoff = gltfMaterial.alphaCutoff;
   material.isDoubleSided = gltfMaterial.doubleSided;
   return material;
}


// Returns the encoded (PNG or JPEG) bytes of an image embedded in the file. The parser has
// already decoded base64 data URIs into memory; images stored in a buffer view (as in .glb
// files) are a range of a loaded buffer. External image files are read by DecodeImages.
std::span<const std::byte>
GetEncodedImage(const fastgltf::Asset& asset, const fastgltf::Image& image) {
   const auto bytesOf = Overloaded{
      [](const fastgltf::sources::Array& source) {
         return std::span<const std::byte>(source.bytes.data(), source.bytes.size());
      },
      [](const fastgltf::sources::Vector& source) {
         return std::span<const std::byte>(source.bytes.data(), source.bytes.size());
      },
      [](const fastgltf::sources::ByteView& source) {
         return source.bytes;
      },
      [](const auto&) -> std::span<const std::byte> {
         throw std::runtime_error("Image data is not in memory (remote URIs are not supported)");
      },
   };

   if (const auto* view = std::get_if<fastgltf::sources::BufferView>(&image.data)) {
      const fastgltf::BufferView& bufferView = asset.bufferViews[view->bufferViewIndex];
      const auto buffer = std::visit(bytesOf, asset.buffers[bufferView.bufferIndex].data);
      if (bufferView.byteOffset + bufferView.byteLength > buffer.size()) {
         throw std::runtime_error("Image buffer view is out of range");
      }
      return buffer.subspan(bufferView.byteOffset, bufferView.byteLength);
   }
   return std::visit(bytesOf, image.data);
}


// Decodes every imported image the model does not share, reading those that are files of
// their own, and builds its mip chain. Each image is independent, so
// they are processed in parallel with the standard library's parallel algorithms. Jobs
// can be very unequal in size (a 4K texture next to a 64x64 one), which a dynamically
// scheduled parallel for_each handles well. An exception escaping a parallel algorithm's
// function terminates the program, so each job catches its own, and the first is rethrown
// afterwards.
void
DecodeImages(ImportContext& context) {
   std::vector<std::exception_ptr> errors(context.model.images.size());
   const auto indices = std::views::iota(std::size_t{0}, context.model.images.size());
   std::for_each(std::execution::par, indices.begin(), indices.end(), [&](const std::size_t i) {
      if (context.model.images[i].sharedTexture) {
         return;
      }
      ImageData& image = context.model.images[i].image;
      try {
         const auto& source = context.asset.images[context.sourceImages[i]];
         std::vector<std::byte> fileData;
         std::span<const std::byte> encoded;
         if (const std::optional<std::filesystem::path> file = GetExternalFile(context.directory, source.data)) {
            fileData = Filesystem::ReadBinaryFile(*file);
            encoded = fileData;
         } else {
            encoded = GetEncodedImage(context.asset, source);
         }
         std::string name = std::move(image.name);
         image = DecodeImage(encoded, image.colorSpace);
         image.name = std::move(name);
         // glTF images are PNG or JPEG, but DecodeImage also reads DDS files, which bring
         // their own mip levels.
         if (image.mipCount == 1 && !IsBlockCompressed(image.format)) {
            GenerateMipChain(image);
         }
      } catch (const std::exception& e) {
         errors[i] = std::make_exception_ptr(std::runtime_error(std::format("Image '{}': {}", image.name, e.what())));
      }
   });
   for (const std::exception_ptr& error : errors) {
      if (error) {
         std::rethrow_exception(error);
      }
   }
}


LightData
ImportLight(const fastgltf::Light& gltfLight) {
   LightData light;
   light.name = gltfLight.name;
   light.color = {gltfLight.color.x(), gltfLight.color.y(), gltfLight.color.z()};
   light.intensity = gltfLight.intensity;

   switch (gltfLight.type) {
      case fastgltf::LightType::Directional:
         light.type = LightType::Directional;
         break;
      case fastgltf::LightType::Point:
         light.type = LightType::Point;
         break;
      case fastgltf::LightType::Spot:
         light.type = LightType::Spot;
         break;
   }

   // glTF says a range of zero or less is invalid; such a light is treated as unlimited
   // rather than as having no effect at all.
   if (gltfLight.range && *gltfLight.range > 0.0f) {
      light.range = *gltfLight.range;
   }

   if (light.type == LightType::Spot) {
      if (gltfLight.innerConeAngle) {
         light.innerConeAngle = *gltfLight.innerConeAngle;
      }
      if (gltfLight.outerConeAngle) {
         light.outerConeAngle = *gltfLight.outerConeAngle;
      }
      // glTF requires 0 <= inner < outer <= pi / 2. A renderer divides by the difference of
      // the angles' cosines, so make sure the cone has some width rather than trusting it.
      light.outerConeAngle = std::clamp(light.outerConeAngle, 1e-3f, std::numbers::pi_v<float> / 2.0f);
      light.innerConeAngle = std::clamp(light.innerConeAngle, 0.0f, light.outerConeAngle * 0.999f);
   }
   return light;
}


void
ImportNodes(ImportContext& context) {
   const fastgltf::Asset& asset = context.asset;
   ModelData& model = context.model;

   model.nodes.resize(asset.nodes.size());
   for (std::size_t i = 0; i < asset.nodes.size(); ++i) {
      const fastgltf::Node& gltfNode = asset.nodes[i];
      NodeData& node = model.nodes[i];
      node.name = gltfNode.name;

      // The parser is asked to decompose matrices, so every node has separate components.
      const auto& trs = std::get<fastgltf::TRS>(gltfNode.transform);
      node.localTransform = rtm::vqv_set(rtm::quat_set(trs.rotation.x(), trs.rotation.y(), trs.rotation.z(), trs.rotation.w()), rtm::vector_set(trs.translation.x(), trs.translation.y(), trs.translation.z()), rtm::vector_set(trs.scale.x(), trs.scale.y(), trs.scale.z()));

      if (gltfNode.meshIndex) {
         node.mesh = ToUint32(*gltfNode.meshIndex, "meshes");
      }
      for (const std::size_t child : gltfNode.children) {
         if (child >= model.nodes.size()) {
            throw std::runtime_error(std::format("Node '{}' has child {}, but there are only {} nodes", node.name, child, model.nodes.size()));
         }
         node.children.push_back(ToUint32(child, "nodes"));
         model.nodes[child].parent = static_cast<uint32_t>(i);
      }
      if (gltfNode.skinIndex) {
         if (*gltfNode.skinIndex >= model.skins.size()) {
            throw std::runtime_error(std::format("Node '{}' has skin {}, but there are only {} skins", node.name, *gltfNode.skinIndex, model.skins.size()));
         }
         node.skin = ToUint32(*gltfNode.skinIndex, "skins");
      }
      if (gltfNode.cameraIndex) {
         context.ignoredFeatures.insert("cameras");
      }
      if (gltfNode.lightIndex) {
         if (*gltfNode.lightIndex >= model.lights.size()) {
            throw std::runtime_error(std::format("Node '{}' has light {}, but there are only {} lights", node.name, *gltfNode.lightIndex, model.lights.size()));
         }
         node.light = ToUint32(*gltfNode.lightIndex, "lights");
      }
   }

   // A file can hold several scenes; the default one is shown, or the first if none is
   // marked. A file with no scenes at all is a library of parts, so every parentless node
   // is shown.
   if (!asset.scenes.empty()) {
      const std::size_t scene = asset.defaultScene.value_or(0);
      for (const std::size_t node : asset.scenes[scene].nodeIndices) {
         model.rootNodes.push_back(ToUint32(node, "nodes"));
      }
   } else {
      for (std::size_t i = 0; i < model.nodes.size(); ++i) {
         if (!model.nodes[i].parent) {
            model.rootNodes.push_back(static_cast<uint32_t>(i));
         }
      }
   }
}


// glTF matrices are column-major, for column vectors (p' = M p); the engine uses row vectors
// (p' = p M), whose matrix is the transpose. So each column of the glTF matrix is a row of
// the engine's: the first three columns are the x, y and z axes, and the fourth the
// translation. The bottom row of an affine glTF matrix is (0, 0, 0, 1), and is dropped.
rtm::matrix3x4f
ToRowVectorMatrix(const fastgltf::math::fmat4x4& matrix) {
   const auto row = [&](const std::size_t column) {
      const fastgltf::math::fvec4& c = matrix.col(column);
      return rtm::vector_set(c.x(), c.y(), c.z(), 0.0f);
   };
   return rtm::matrix3x4f{row(0), row(1), row(2), rtm::vector_set_w(row(3), 1.0f)};
}


SkinData
ImportSkin(const fastgltf::Asset& asset, const fastgltf::Skin& gltfSkin) {
   SkinData skin;
   skin.name = gltfSkin.name;
   for (const std::size_t joint : gltfSkin.joints) {
      if (joint >= asset.nodes.size()) {
         throw std::runtime_error(std::format("Skin '{}' has joint {}, but there are only {} nodes", skin.name, joint, asset.nodes.size()));
      }
      skin.joints.push_back(ToUint32(joint, "nodes"));
   }

   skin.inverseBindMatrices.assign(skin.joints.size(), rtm::matrix_identity());
   if (gltfSkin.inverseBindMatrices) {
      const fastgltf::Accessor& accessor = asset.accessors[*gltfSkin.inverseBindMatrices];
      if (accessor.count < skin.joints.size()) {
         throw std::runtime_error(std::format("Skin '{}' has {} joints but {} inverse bind matrices", skin.name, skin.joints.size(), accessor.count));
      }
      fastgltf::iterateAccessorWithIndex<fastgltf::math::fmat4x4>(asset, accessor, [&](const fastgltf::math::fmat4x4& matrix, const std::size_t i) {
         if (i < skin.inverseBindMatrices.size()) {
            skin.inverseBindMatrices[i] = ToRowVectorMatrix(matrix);
         }
      });
   }
   return skin;
}


// Reads an animation's channels as they are, keys and all (see AnimationChannelData).
// Channels the engine cannot play are skipped and reported: morph target weights, and
// channels with no target node (which an extension such as KHR_animation_pointer would
// give a target of its own).
AnimationData
ImportAnimation(ImportContext& context, const fastgltf::Animation& gltfAnimation) {
   const fastgltf::Asset& asset = context.asset;
   AnimationData animation;
   animation.name = gltfAnimation.name;
   for (const fastgltf::AnimationChannel& gltfChannel : gltfAnimation.channels) {
      if (gltfChannel.path == fastgltf::AnimationPath::Weights) {
         context.ignoredFeatures.insert("morph target weight animation");
         continue;
      }
      if (!gltfChannel.nodeIndex) {
         context.ignoredFeatures.insert("animation channels without a target node");
         continue;
      }
      if (*gltfChannel.nodeIndex >= asset.nodes.size() || gltfChannel.samplerIndex >= gltfAnimation.samplers.size()) {
         throw std::runtime_error(std::format("Animation '{}' has a channel for node {} with sampler {}, but there are only {} nodes and {} samplers", animation.name, *gltfChannel.nodeIndex, gltfChannel.samplerIndex, asset.nodes.size(), gltfAnimation.samplers.size()));
      }
      const fastgltf::AnimationSampler& sampler = gltfAnimation.samplers[gltfChannel.samplerIndex];

      AnimationChannelData channel;
      channel.node = ToUint32(*gltfChannel.nodeIndex, "nodes");
      switch (gltfChannel.path) {
         case fastgltf::AnimationPath::Translation:
            channel.path = AnimationPath::Translation;
            break;
         case fastgltf::AnimationPath::Rotation:
            channel.path = AnimationPath::Rotation;
            break;
         default:
            channel.path = AnimationPath::Scale;
            break;
      }
      switch (sampler.interpolation) {
         case fastgltf::AnimationInterpolation::Linear:
            channel.interpolation = AnimationInterpolation::Linear;
            break;
         case fastgltf::AnimationInterpolation::Step:
            channel.interpolation = AnimationInterpolation::Step;
            break;
         case fastgltf::AnimationInterpolation::CubicSpline:
            channel.interpolation = AnimationInterpolation::CubicSpline;
            break;
      }

      const fastgltf::Accessor& input = asset.accessors[sampler.inputAccessor];
      const fastgltf::Accessor& output = asset.accessors[sampler.outputAccessor];
      channel.times.reserve(input.count);
      fastgltf::iterateAccessor<float>(asset, input, [&](const float time) {
         channel.times.push_back(time);
      });
      // Rotations may be stored as normalized integers (KHR_mesh_quantization); the accessor
      // functions convert them to floats.
      channel.values.reserve(output.count);
      if (channel.path == AnimationPath::Rotation) {
         fastgltf::iterateAccessor<fastgltf::math::fvec4>(asset, output, [&](const fastgltf::math::fvec4& value) {
            channel.values.push_back(rtm::vector_set(value.x(), value.y(), value.z(), value.w()));
         });
      } else {
         fastgltf::iterateAccessor<fastgltf::math::fvec3>(asset, output, [&](const fastgltf::math::fvec3& value) {
            channel.values.push_back(rtm::vector_set(value.x(), value.y(), value.z(), 0.0f));
         });
      }

      // Checked here, so that sampling a channel never reads past its values.
      const std::size_t valuesPerKey = channel.interpolation == AnimationInterpolation::CubicSpline ? 3 : 1;
      if (channel.times.empty() || channel.values.size() != channel.times.size() * valuesPerKey) {
         throw std::runtime_error(std::format("Animation '{}' has a channel with {} key times and {} values", animation.name, channel.times.size(), channel.values.size()));
      }
      const bool areTimesFinite = std::ranges::all_of(channel.times, [](const float time) {
         return std::isfinite(time);
      });
      if (!areTimesFinite || !std::ranges::is_sorted(channel.times)) {
         throw std::runtime_error(std::format("Animation '{}' has a channel whose key times are not finite and increasing", animation.name));
      }
      animation.channels.push_back(std::move(channel));
   }
   return animation;
}


// Every joint index in a skinned mesh's vertices must name a joint of each skin the mesh is
// bound with, or skinning would read past the end of the skin.
void
CheckSkinBindings(const ModelData& model) {
   for (const NodeData& node : model.nodes) {
      if (!node.mesh || !node.skin || !model.meshes[*node.mesh].isSkinned) {
         continue;
      }
      const MeshData& mesh = model.meshes[*node.mesh];
      const std::size_t jointCount = model.skins[*node.skin].joints.size();
      for (const SubmeshData& submesh : mesh.submeshes) {
         for (uint32_t i = submesh.baseVertex; i < submesh.baseVertex + submesh.vertexCount; ++i) {
            for (const uint16_t joint : model.skinVertices[i].joints) {
               if (joint >= jointCount) {
                  throw std::runtime_error(std::format("Mesh '{}' is bound to joint {}, but node '{}' binds it with a skin of {} joints", mesh.name, joint, node.name, jointCount));
               }
            }
         }
      }
   }
}


// Lists the extensions the file uses that the importer does not understand among the
// skipped features. fastgltf ignores them silently, as the specification allows, but they
// often change how a model looks: KHR_materials_transmission, for example, makes a surface
// see-through, and without it the surface is drawn opaque.
void
ReportUnsupportedExtensions(ImportContext& context) {
   const std::vector<std::string> supported = fastgltf::stringifyExtensionBits(s_SupportedExtensions);
   for (const std::string& extension : context.asset.extensionsUsed) {
      if (!std::ranges::contains(supported, extension)) {
         context.ignoredFeatures.insert(std::format("extension {}", extension));
      }
   }
}


fastgltf::Asset
Parse(const std::filesystem::path& path, const fastgltf::Options options) {
   auto data = fastgltf::GltfDataBuffer::FromPath(path);
   if (data.error() != fastgltf::Error::None) {
      throw std::runtime_error(std::format("Failed to read '{}': {}", Filesystem::ToUtf8(path), fastgltf::getErrorMessage(data.error())));
   }

   fastgltf::Parser parser(s_SupportedExtensions);
   auto asset = parser.loadGltf(data.get(), path.parent_path(), options);
   if (asset.error() != fastgltf::Error::None) {
      throw std::runtime_error(std::format("Failed to load '{}': {}", Filesystem::ToUtf8(path), fastgltf::getErrorMessage(asset.error())));
   }
   return std::move(asset.get());
}

}


ModelData
ImportGltf(const std::filesystem::path& path, const FindImageFileTexture& findTexture) {
   const auto startTime = std::chrono::steady_clock::now();

   // Load external buffers into memory, split node matrices into translation, rotation and
   // scale, and give every primitive indices. External images are left as their URIs, and
   // read only if they are decoded: a shared image file is not read at all.
   constexpr auto options = fastgltf::Options::LoadExternalBuffers | fastgltf::Options::DecomposeNodeMatrices | fastgltf::Options::GenerateMeshIndices;
   const fastgltf::Asset asset = Parse(path, options);

   ModelData model;
   ImportContext context{.asset = asset, .model = model, .directory = path.parent_path(), .findTexture = findTexture};

   // Materials first, so that the images they use are known before decoding starts.
   model.materials.reserve(asset.materials.size());
   for (const fastgltf::Material& material : asset.materials) {
      model.materials.push_back(ImportMaterial(context, material));
   }

   model.meshes.reserve(asset.meshes.size());
   for (const fastgltf::Mesh& mesh : asset.meshes) {
      model.meshes.push_back(ImportMesh(context, mesh));
   }

   // Lights and skins before nodes, which refer to them.
   model.lights.reserve(asset.lights.size());
   for (const fastgltf::Light& light : asset.lights) {
      model.lights.push_back(ImportLight(light));
   }
   model.skins.reserve(asset.skins.size());
   for (const fastgltf::Skin& skin : asset.skins) {
      model.skins.push_back(ImportSkin(asset, skin));
   }

   ImportNodes(context);
   CheckSkinBindings(model);

   model.animations.reserve(asset.animations.size());
   for (const fastgltf::Animation& animation : asset.animations) {
      model.animations.push_back(ImportAnimation(context, animation));
   }
   ReportUnsupportedExtensions(context);

   DecodeImages(context);

   if (!context.ignoredFeatures.empty()) {
      std::string list;
      for (const std::string& feature : context.ignoredFeatures) {
         list += list.empty() ? feature : ", " + feature;
      }
      PKZL_CORE_LOG_WARN("'{}' uses features the importer does not support, which were skipped: {}", Filesystem::ToUtf8(path.filename()), list);
   }

   std::size_t submeshCount = 0;
   for (const MeshData& mesh : model.meshes) {
      submeshCount += mesh.submeshes.size();
   }
   const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTime).count();
   PKZL_CORE_LOG_INFO("Imported '{}' in {} ms: {} nodes, {} meshes ({} submeshes), {} vertices, {} triangles, {} materials, {} images, {} skins, {} animations", Filesystem::ToUtf8(path.filename()), milliseconds, model.nodes.size(), model.meshes.size(), submeshCount, model.vertices.size(), model.indices.size() / 3, model.materials.size(), model.images.size(), model.skins.size(), model.animations.size());

   return model;
}


std::vector<std::filesystem::path>
ListGltfDependencies(const std::filesystem::path& path) {
   // Without the Load* options, fastgltf leaves external buffers and images as the URIs the
   // file gives, which is all that is wanted here.
   const fastgltf::Asset asset = Parse(path, fastgltf::Options::None);

   std::vector<std::filesystem::path> dependencies;
   const auto add = [&](const fastgltf::DataSource& source) {
      if (std::optional<std::filesystem::path> dependency = GetExternalFile(path.parent_path(), source); dependency && !std::ranges::contains(dependencies, *dependency)) {
         dependencies.push_back(std::move(*dependency));
      }
   };
   for (const fastgltf::Buffer& buffer : asset.buffers) {
      add(buffer.data);
   }
   for (const fastgltf::Image& image : asset.images) {
      add(image.data);
   }
   return dependencies;
}

}
