#include "Pikzel/Asset/GltfImporter.h"
#include "Pikzel/Core/Log.h"

#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/types.hpp>

#include <mikktspace.h>

#include <rtm/vqvf.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <chrono>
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
#include <unordered_map>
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
//  - KHR_lights_punctual adds directional, point and spot lights (see ImportLight).
constexpr auto s_SupportedExtensions = fastgltf::Extensions::KHR_mesh_quantization | fastgltf::Extensions::KHR_texture_transform | fastgltf::Extensions::KHR_materials_emissive_strength | fastgltf::Extensions::KHR_lights_punctual;


// State shared by the steps of one import.
struct ImportContext {
   const fastgltf::Asset& asset;
   ModelData& model;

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


uint32_t ToUint32(const std::size_t value, const std::string_view what) {
   if (value > std::numeric_limits<uint32_t>::max()) {
      throw std::runtime_error(std::format("Too many {} ({})", what, value));
   }
   return static_cast<uint32_t>(value);
}


const fastgltf::Accessor* FindAccessor(const fastgltf::Asset& asset, const fastgltf::Primitive& primitive, const std::string_view attribute) {
   const auto it = primitive.findAttribute(attribute);
   return it != primitive.attributes.end() ? &asset.accessors[it->accessorIndex] : nullptr;
}


// Converts strips and fans to lists, so that every submesh is drawn the same way.
std::vector<uint32_t> ToTriangleList(const std::vector<uint32_t>& indices, const fastgltf::PrimitiveType type) {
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
// for each of them.
void GenerateFlatNormals(std::vector<MeshVertex>& vertices, std::vector<uint32_t>& indices) {
   std::vector<MeshVertex> flatVertices;
   flatVertices.reserve(indices.size());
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


// Generates MikkTSpace tangents, which is what glTF requires when a file has none.
//
// A normal map holds normals relative to a tangent frame, and only decodes correctly in the
// frame the baking tool used. MikkTSpace is the de facto standard for that frame, and it is
// defined per triangle corner, not per vertex: corners that share a vertex can need
// different tangents, for example on either side of a UV seam or of a mirrored texture.
// So the triangles are first split into separate corners, MikkTSpace fills in each corner's
// tangent, and corners that came out identical in every attribute are merged back into one
// vertex.
//
// Texture coordinates are given to MikkTSpace with v flipped (1 - v). glTF puts (0, 0) at
// the top-left of an image, while tangent-space normal maps (and the bakers that make them)
// expect the bitangent to point up the image, the OpenGL convention.
void GenerateTangents(std::vector<MeshVertex>& vertices, std::vector<uint32_t>& indices) {
   std::vector<MeshVertex> corners;
   corners.reserve(indices.size());
   for (const uint32_t index : indices) {
      corners.push_back(vertices[index]);
   }

   // MikkTSpace is a C library: it asks for mesh data through function pointers, passing
   // back the user data pointer. Captureless lambdas convert to plain function pointers.
   SMikkTSpaceInterface callbacks = {};
   callbacks.m_getNumFaces = [](const SMikkTSpaceContext* context) {
      return static_cast<int>(static_cast<std::vector<MeshVertex>*>(context->m_pUserData)->size() / 3);
   };
   callbacks.m_getNumVerticesOfFace = [](const SMikkTSpaceContext*, int) {
      return 3;
   };
   callbacks.m_getPosition = [](const SMikkTSpaceContext* context, float position[], const int face, const int corner) {
      const MeshVertex& vertex = (*static_cast<std::vector<MeshVertex>*>(context->m_pUserData))[face * 3 + corner];
      std::ranges::copy(vertex.position, position);
   };
   callbacks.m_getNormal = [](const SMikkTSpaceContext* context, float normal[], const int face, const int corner) {
      const MeshVertex& vertex = (*static_cast<std::vector<MeshVertex>*>(context->m_pUserData))[face * 3 + corner];
      std::ranges::copy(vertex.normal, normal);
   };
   callbacks.m_getTexCoord = [](const SMikkTSpaceContext* context, float uv[], const int face, const int corner) {
      const MeshVertex& vertex = (*static_cast<std::vector<MeshVertex>*>(context->m_pUserData))[face * 3 + corner];
      uv[0] = vertex.uv[0];
      uv[1] = 1.0f - vertex.uv[1];
   };
   callbacks.m_setTSpaceBasic = [](const SMikkTSpaceContext* context, const float tangent[], const float sign, const int face, const int corner) {
      MeshVertex& vertex = (*static_cast<std::vector<MeshVertex>*>(context->m_pUserData))[face * 3 + corner];
      vertex.tangent = {tangent[0], tangent[1], tangent[2], sign};
   };

   SMikkTSpaceContext mikkContext = {};
   mikkContext.m_pInterface = &callbacks;
   mikkContext.m_pUserData = &corners;
   if (!genTangSpaceDefault(&mikkContext)) {
      throw std::runtime_error("Tangent generation failed");
   }

   // Merge identical corners. Every member of MeshVertex is a float, with no padding, so
   // comparing bytes compares values. (0.0 and -0.0 differ as bytes, which only means two
   // such corners stay separate: harmless.) The keys view into corners, which no longer
   // changes size.
   static_assert(sizeof(MeshVertex) == 12 * sizeof(float), "MeshVertex must be all floats, with no padding");
   const auto bytes = [](const MeshVertex& vertex) {
      return std::string_view(reinterpret_cast<const char*>(&vertex), sizeof(MeshVertex));
   };
   std::unordered_map<std::string_view, uint32_t> merged;
   merged.reserve(corners.size());
   vertices.clear();
   for (std::size_t i = 0; i < corners.size(); ++i) {
      const auto [it, isNew] = merged.try_emplace(bytes(corners[i]), static_cast<uint32_t>(vertices.size()));
      if (isNew) {
         vertices.push_back(corners[i]);
      }
      indices[i] = it->second;
   }
}


void ImportPrimitive(ImportContext& context, const fastgltf::Primitive& primitive, MeshData& mesh) {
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

   if (FindAccessor(asset, primitive, "COLOR_0")) {
      context.ignoredFeatures.insert("vertex colors");
   }
   if (FindAccessor(asset, primitive, "JOINTS_0")) {
      context.ignoredFeatures.insert("skinning");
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
      GenerateFlatNormals(vertices, indices);
   }

   // Tangents are only needed by normal maps, and generating them is slow on large meshes,
   // so they are only generated where a normal map will use them. glTF says tangents in the
   // file must be used as they are, even when normals were generated.
   const bool hasNormalMap = primitive.materialIndex && *primitive.materialIndex < context.model.materials.size() && context.model.materials[*primitive.materialIndex].normalImage;
   if (hasNormalMap && !tangents) {
      if (uvs) {
         GenerateTangents(vertices, indices);
      } else {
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

   context.model.vertices.insert(context.model.vertices.end(), vertices.begin(), vertices.end());
   context.model.indices.insert(context.model.indices.end(), indices.begin(), indices.end());
   mesh.submeshes.push_back(submesh);
}


MeshData ImportMesh(ImportContext& context, const fastgltf::Mesh& gltfMesh) {
   MeshData mesh;
   mesh.name = gltfMesh.name;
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
std::optional<uint32_t> ImportTexture(ImportContext& context, const fastgltf::TextureInfo& textureInfo, const ColorSpace colorSpace) {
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
      ImageData& image = context.model.images[it->second];
      if (image.colorSpace != colorSpace) {
         PKZL_CORE_LOG_WARN("Image '{}' is used both as color (sRGB) and as data (linear). It is imported as {}.", image.name, image.colorSpace == ColorSpace::Srgb ? "sRGB" : "linear");
      }
      return it->second;
   }

   const uint32_t index = ToUint32(context.model.images.size(), "images");
   ImageData& image = context.model.images.emplace_back();
   image.name = context.asset.images[gltfImage].name;
   if (image.name.empty()) {
      image.name = std::format("image {}", gltfImage);
   }
   image.colorSpace = colorSpace;
   context.imageIndices.emplace(gltfImage, index);
   context.sourceImages.push_back(gltfImage);
   return index;
}


MaterialData ImportMaterial(ImportContext& context, const fastgltf::Material& gltfMaterial) {
   MaterialData material;
   material.name = gltfMaterial.name;

   const auto& pbr = gltfMaterial.pbrData;
   material.baseColorFactor = {pbr.baseColorFactor.x(), pbr.baseColorFactor.y(), pbr.baseColorFactor.z(), pbr.baseColorFactor.w()};
   if (pbr.baseColorTexture) {
      material.baseColorImage = ImportTexture(context, *pbr.baseColorTexture, ColorSpace::Srgb);
   }

   material.metallicFactor = pbr.metallicFactor;
   material.roughnessFactor = pbr.roughnessFactor;
   if (pbr.metallicRoughnessTexture) {
      material.metallicRoughnessImage = ImportTexture(context, *pbr.metallicRoughnessTexture, ColorSpace::Linear);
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
   // factor. It is folded into the factor, which is the only place it is used.
   const float emissiveStrength = gltfMaterial.emissiveStrength;
   material.emissiveFactor = {gltfMaterial.emissiveFactor.x() * emissiveStrength, gltfMaterial.emissiveFactor.y() * emissiveStrength, gltfMaterial.emissiveFactor.z() * emissiveStrength};
   if (gltfMaterial.emissiveTexture) {
      material.emissiveImage = ImportTexture(context, *gltfMaterial.emissiveTexture, ColorSpace::Srgb);
   }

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


// Returns the encoded (PNG or JPEG) bytes of an image. The parser has already loaded
// external files and decoded base64 data URIs into memory; images stored in a buffer view
// (as in .glb files) are a range of a loaded buffer.
std::span<const std::byte> GetEncodedImage(const fastgltf::Asset& asset, const fastgltf::Image& image) {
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


// Decodes every imported image and builds its mip chain. Each image is independent, so
// they are processed in parallel with the standard library's parallel algorithms. Jobs
// can be very unequal in size (a 4K texture next to a 64x64 one), which a dynamically
// scheduled parallel for_each handles well. An exception escaping a parallel algorithm's
// function terminates the program, so each job catches its own, and the first is rethrown
// afterwards.
void DecodeImages(ImportContext& context) {
   std::vector<std::exception_ptr> errors(context.model.images.size());
   const auto indices = std::views::iota(std::size_t{0}, context.model.images.size());
   std::for_each(std::execution::par, indices.begin(), indices.end(), [&](const std::size_t i) {
      ImageData& image = context.model.images[i];
      try {
         const auto& source = context.asset.images[context.sourceImages[i]];
         std::string name = std::move(image.name);
         image = DecodeImage(GetEncodedImage(context.asset, source), image.colorSpace);
         image.name = std::move(name);
         GenerateMipChain(image);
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


LightData ImportLight(const fastgltf::Light& gltfLight) {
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


void ImportNodes(ImportContext& context) {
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


// Lists the extensions the file uses that the importer does not understand among the
// skipped features. fastgltf ignores them silently, as the specification allows, but they
// often change how a model looks: KHR_materials_transmission, for example, makes a surface
// see-through, and without it the surface is drawn opaque.
void ReportUnsupportedExtensions(ImportContext& context) {
   const std::vector<std::string> supported = fastgltf::stringifyExtensionBits(s_SupportedExtensions);
   for (const std::string& extension : context.asset.extensionsUsed) {
      if (!std::ranges::contains(supported, extension)) {
         context.ignoredFeatures.insert(std::format("extension {}", extension));
      }
   }
}


fastgltf::Asset Parse(const std::filesystem::path& path, const fastgltf::Options options) {
   auto data = fastgltf::GltfDataBuffer::FromPath(path);
   if (data.error() != fastgltf::Error::None) {
      throw std::runtime_error(std::format("Failed to read '{}': {}", path.string(), fastgltf::getErrorMessage(data.error())));
   }

   fastgltf::Parser parser(s_SupportedExtensions);
   auto asset = parser.loadGltf(data.get(), path.parent_path(), options);
   if (asset.error() != fastgltf::Error::None) {
      throw std::runtime_error(std::format("Failed to load '{}': {}", path.string(), fastgltf::getErrorMessage(asset.error())));
   }
   return std::move(asset.get());
}

}


ModelData ImportGltf(const std::filesystem::path& path) {
   const auto startTime = std::chrono::steady_clock::now();

   // Load external buffers and images into memory, split node matrices into translation,
   // rotation and scale, and give every primitive indices.
   constexpr auto options = fastgltf::Options::LoadExternalBuffers | fastgltf::Options::LoadExternalImages | fastgltf::Options::DecomposeNodeMatrices | fastgltf::Options::GenerateMeshIndices;
   const fastgltf::Asset asset = Parse(path, options);

   ModelData model;
   ImportContext context{.asset = asset, .model = model};

   // Materials first, so that the images they use are known before decoding starts.
   model.materials.reserve(asset.materials.size());
   for (const fastgltf::Material& material : asset.materials) {
      model.materials.push_back(ImportMaterial(context, material));
   }

   model.meshes.reserve(asset.meshes.size());
   for (const fastgltf::Mesh& mesh : asset.meshes) {
      model.meshes.push_back(ImportMesh(context, mesh));
   }

   // Lights before nodes, which refer to them.
   model.lights.reserve(asset.lights.size());
   for (const fastgltf::Light& light : asset.lights) {
      model.lights.push_back(ImportLight(light));
   }

   ImportNodes(context);

   if (!asset.animations.empty()) {
      context.ignoredFeatures.insert("animations");
   }
   ReportUnsupportedExtensions(context);

   DecodeImages(context);

   if (!context.ignoredFeatures.empty()) {
      std::string list;
      for (const std::string& feature : context.ignoredFeatures) {
         list += list.empty() ? feature : ", " + feature;
      }
      PKZL_CORE_LOG_WARN("'{}' uses features the importer does not support, which were skipped: {}", path.filename().string(), list);
   }

   std::size_t submeshCount = 0;
   for (const MeshData& mesh : model.meshes) {
      submeshCount += mesh.submeshes.size();
   }
   const auto milliseconds = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTime).count();
   PKZL_CORE_LOG_INFO("Imported '{}' in {} ms: {} nodes, {} meshes ({} submeshes), {} vertices, {} triangles, {} materials, {} images", path.filename().string(), milliseconds, model.nodes.size(), model.meshes.size(), submeshCount, model.vertices.size(), model.indices.size() / 3, model.materials.size(), model.images.size());

   return model;
}



std::vector<std::filesystem::path> ListGltfDependencies(const std::filesystem::path& path) {
   // Without the Load* options, fastgltf leaves external buffers and images as the URIs the
   // file gives, which is all that is wanted here.
   const fastgltf::Asset asset = Parse(path, fastgltf::Options::None);

   std::vector<std::filesystem::path> dependencies;
   const auto add = [&](const fastgltf::DataSource& source) {
      if (const auto* uri = std::get_if<fastgltf::sources::URI>(&source); uri != nullptr && uri->uri->isLocalPath()) {
         std::filesystem::path dependency = (path.parent_path() / uri->uri->fspath()).lexically_normal();
         if (!std::ranges::contains(dependencies, dependency)) {
            dependencies.push_back(std::move(dependency));
         }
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
