#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Core/BinaryStream.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/PackFile.h"

#include <rtm/matrix3x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <array>
#include <bit>
#include <format>
#include <fstream>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

// Increment whenever the layout of any asset type changes.
//  2: skeletons; skins on meshes; skeletons on models.
//  3: clips; clips on models' skeletons.
//  4: clips' root tracks and events.
//  5: textures' format (block-compressed textures).
//  6: animation graphs.
//  7: materials' specular weight and color (KHR_materials_specular).
//  8: animation graph inputs' limits and unit.
//  9: animation graph nodes' inputs (blending).
// 10: animation graph nodes' synchronisation.
// 11: animation graph Bool inputs; Blends' synchronisation as a value slot.
// 12: animation graph clip inputs.
// 13: additive clips; bone masks; animation graph Layered Blend and Additive nodes.
// 14: animation graph Blend Space nodes, which replace Blend nodes.
// 15: animation graph State Machine nodes and trigger inputs; nodes' sources as paths.
// 16: animation graph IK nodes and target inputs.
// 17: animation graph Vector3 and Quaternion inputs and Target Transform nodes; IK nodes read
//     their targets from value slots.
// 20: materials hold OpenPBR parameters.
// 21: materials' OpenPBR coat, fuzz, thin film and specular anisotropy.
// 22: materials' OpenPBR transmission and thickness.
// 23: ragdolls' cone axes, relaxed rotations, relaxed springs and soft limits.
// 25: animation graph CCD and damped least squares IK nodes.
// 26: materials' grid pattern.
// 27: animation graph transitions' condition groups.
// 28: animation graph state machines' Entry choices and Exits.
// 29: animation graph One Shot nodes.
// 32: clips' warp windows' contact joints and offsets.
// 33: animation graph transitions' blend (cross-fade or inertialize).
// 34: animation graph Play Clips' Mirror slot.
// 35: animation graph Two-Bone IK nodes' rotation weight slot.
// 36: meshes' levels of detail.
// 40: ragdoll bones that collide with their own ragdoll.
constexpr uint32_t s_AssetFileVersion = 40;

constexpr std::array<char, 4> s_Magic = {'P', 'K', 'Z', 'A'};

// The fewest bytes a node or submesh can occupy, for checking counts before allocating.
constexpr std::size_t s_MinNodeSize = 4;
constexpr std::size_t s_MinSubmeshSize = 16;
constexpr std::size_t s_MinModelSkeletonSize = 24;
constexpr std::size_t s_MinJointSize = 4;
constexpr std::size_t s_MatrixSize = 48;


// --- Writing ---

void
WriteHeader(BinaryWriter& writer, const AssetType type, const AssetId id) {
   writer.Write(s_Magic);
   writer.Write(s_AssetFileVersion);
   writer.Write(type);
   writer.Write(id.High);
   writer.Write(id.Low);
}


void
WriteId(BinaryWriter& writer, const AssetId id) {
   writer.Write(id.High);
   writer.Write(id.Low);
}


// A flag byte, then the value if there is one.
void
WriteOptionalId(BinaryWriter& writer, const std::optional<AssetId>& id) {
   writer.Write(static_cast<uint8_t>(id.has_value()));
   if (id) {
      WriteId(writer, *id);
   }
}


void
WriteOptionalIndex(BinaryWriter& writer, const std::optional<uint32_t>& index) {
   writer.Write(static_cast<uint8_t>(index.has_value()));
   if (index) {
      writer.Write(*index);
   }
}


void
WriteVector3(BinaryWriter& writer, const rtm::vector4f& vector) {
   writer.Write(std::array<float, 3>{rtm::vector_get_x(vector), rtm::vector_get_y(vector), rtm::vector_get_z(vector)});
}


void
WriteBounds(BinaryWriter& writer, const BoundingBox& bounds) {
   WriteVector3(writer, bounds.min);
   WriteVector3(writer, bounds.max);
}


void
WriteTransform(BinaryWriter& writer, const rtm::vqvf& transform) {
   const rtm::quatf rotation = transform.rotation;
   writer.Write(std::array<float, 4>{rtm::quat_get_x(rotation), rtm::quat_get_y(rotation), rtm::quat_get_z(rotation), rtm::quat_get_w(rotation)});
   WriteVector3(writer, transform.translation);
   WriteVector3(writer, transform.scale);
}


// An affine matrix as its four rows of three: the x, y and z axes, then the translation.
void
WriteMatrix(BinaryWriter& writer, const rtm::matrix3x4f& matrix) {
   WriteVector3(writer, matrix.x_axis);
   WriteVector3(writer, matrix.y_axis);
   WriteVector3(writer, matrix.z_axis);
   WriteVector3(writer, matrix.w_axis);
}


void
WriteLight(BinaryWriter& writer, const LightData& light) {
   writer.WriteString(light.name);
   writer.Write(light.type);
   writer.Write(light.color);
   writer.Write(light.intensity);
   writer.Write(static_cast<uint8_t>(light.range.has_value()));
   writer.Write(light.range.value_or(0.0f));
   writer.Write(light.innerConeAngle);
   writer.Write(light.outerConeAngle);
}


// --- Reading ---

// Reads an enumerator stored as its underlying value, rejecting values past last.
template<typename Enum>
Enum
ReadEnum(BinaryReader& reader, const Enum last, const std::string_view what) {
   const auto value = reader.Read<std::underlying_type_t<Enum>>();
   if (value > static_cast<std::underlying_type_t<Enum>>(last)) {
      throw std::runtime_error(std::format("{} has the unknown value {}", what, value));
   }
   return static_cast<Enum>(value);
}


bool
ReadFlag(BinaryReader& reader) {
   const auto flag = reader.Read<uint8_t>();
   if (flag > 1) {
      throw std::runtime_error(std::format("Corrupt data: a flag byte of {}", flag));
   }
   return flag == 1;
}


AssetId
ReadId(BinaryReader& reader) {
   AssetId id;
   id.High = reader.Read<uint64_t>();
   id.Low = reader.Read<uint64_t>();
   return id;
}


std::optional<AssetId>
ReadOptionalId(BinaryReader& reader) {
   if (!ReadFlag(reader)) {
      return std::nullopt;
   }
   return ReadId(reader);
}


std::optional<uint32_t>
ReadOptionalIndex(BinaryReader& reader) {
   if (!ReadFlag(reader)) {
      return std::nullopt;
   }
   return reader.Read<uint32_t>();
}


rtm::vector4f
ReadVector3(BinaryReader& reader) {
   const auto values = reader.Read<std::array<float, 3>>();
   return rtm::vector_set(values[0], values[1], values[2], 0.0f);
}


BoundingBox
ReadBounds(BinaryReader& reader) {
   BoundingBox bounds;
   bounds.min = ReadVector3(reader);
   bounds.max = ReadVector3(reader);
   return bounds;
}


rtm::vqvf
ReadTransform(BinaryReader& reader) {
   const auto rotation = reader.Read<std::array<float, 4>>();
   const rtm::vector4f translation = ReadVector3(reader);
   const rtm::vector4f scale = ReadVector3(reader);
   return rtm::vqv_set(rtm::quat_set(rotation[0], rotation[1], rotation[2], rotation[3]), translation, scale);
}


rtm::matrix3x4f
ReadMatrix(BinaryReader& reader) {
   const rtm::vector4f x = ReadVector3(reader);
   const rtm::vector4f y = ReadVector3(reader);
   const rtm::vector4f z = ReadVector3(reader);
   const rtm::vector4f w = rtm::vector_set_w(ReadVector3(reader), 1.0f);
   return rtm::matrix3x4f{x, y, z, w};
}


LightData
ReadLight(BinaryReader& reader) {
   LightData light;
   light.name = reader.ReadString();
   light.type = ReadEnum(reader, LightType::Spot, "A light's type");
   light.color = reader.Read<std::array<float, 3>>();
   light.intensity = reader.Read<float>();
   const bool hasRange = ReadFlag(reader);
   const auto range = reader.Read<float>();
   if (hasRange) {
      light.range = range;
   }
   light.innerConeAngle = reader.Read<float>();
   light.outerConeAngle = reader.Read<float>();
   return light;
}


// Checks the header, leaving the reader at the start of the asset's data.
void
ReadHeader(BinaryReader& reader, const AssetType expectedType, const AssetId expectedId) {
   if (reader.Read<std::array<char, 4>>() != s_Magic) {
      throw std::runtime_error("Not a compiled asset file");
   }
   const auto version = reader.Read<uint32_t>();
   if (version != s_AssetFileVersion) {
      throw std::runtime_error(std::format("The file is compiled asset format version {}, but this engine reads version {}", version, s_AssetFileVersion));
   }
   const AssetType type = ReadEnum(reader, AssetType::CollisionMesh, "The asset type");
   if (type != expectedType) {
      throw std::runtime_error(std::format("The file holds a {}, not a {}", GetAssetTypeName(type), GetAssetTypeName(expectedType)));
   }
   const AssetId id = ReadId(reader);
   if (id != expectedId) {
      throw std::runtime_error(std::format("The file holds asset {}, not {}", id, expectedId));
   }
}


void
CheckIndex(const uint32_t index, const std::size_t count, const std::string_view what) {
   if (index >= count) {
      throw std::runtime_error(std::format("Corrupt data: {} {} is out of range (there are {})", what, index, count));
   }
}


// --- Each asset type's data ---

void
WriteData(BinaryWriter& writer, const TextureAsset& texture) {
   writer.WriteString(texture.name);
   writer.Write(texture.width);
   writer.Write(texture.height);
   writer.Write(texture.mipCount);
   writer.Write(texture.colorSpace);
   writer.Write(texture.format);
   writer.WriteVector(texture.texels);
}


// Everything about a texture but its texels, which follow.
void
ReadTextureDescription(BinaryReader& reader, TextureAsset& texture) {
   texture.name = reader.ReadString();
   texture.width = reader.Read<uint32_t>();
   texture.height = reader.Read<uint32_t>();
   texture.mipCount = reader.Read<uint32_t>();
   texture.colorSpace = ReadEnum(reader, ColorSpace::Srgb, "A texture's color space");
   texture.format = ReadEnum(reader, ImageFormat::BC7, "A texture's format");
   if (texture.width == 0 || texture.height == 0 || texture.mipCount == 0 || texture.mipCount > static_cast<uint32_t>(std::bit_width(std::max(texture.width, texture.height)))) {
      throw std::runtime_error(std::format("Corrupt data: a {}x{} texture with {} mip levels", texture.width, texture.height, texture.mipCount));
   }
}


void
ReadData(BinaryReader& reader, TextureAsset& texture) {
   ReadTextureDescription(reader, texture);
   texture.texels = reader.ReadVector<std::byte>();
   if (texture.texels.size() != GetImageSize(texture.format, texture.width, texture.height, texture.mipCount)) {
      throw std::runtime_error(std::format("Corrupt data: {} bytes of texels for a {}x{} texture with {} mip levels", texture.texels.size(), texture.width, texture.height, texture.mipCount));
   }
}


void
WriteData(BinaryWriter& writer, const MaterialAsset& material) {
   writer.WriteString(material.name);
   writer.Write(material.baseWeight);
   writer.Write(material.baseColor);
   writer.Write(material.baseMetalness);
   writer.Write(material.baseDiffuseRoughness);
   WriteOptionalId(writer, material.baseColorTexture);
   WriteOptionalId(writer, material.metalnessRoughnessTexture);
   writer.Write(material.specularWeight);
   writer.Write(material.specularColor);
   writer.Write(material.specularRoughness);
   writer.Write(material.specularIor);
   WriteOptionalId(writer, material.specularWeightTexture);
   WriteOptionalId(writer, material.specularColorTexture);
   writer.Write(material.specularRoughnessAnisotropy);
   WriteOptionalId(writer, material.specularAnisotropyTexture);
   writer.Write(material.transmissionWeight);
   writer.Write(material.transmissionColor);
   writer.Write(material.transmissionDepth);
   WriteOptionalId(writer, material.transmissionWeightTexture);
   writer.Write(material.thinFilmWeight);
   writer.Write(material.thinFilmThickness);
   writer.Write(material.thinFilmIor);
   WriteOptionalId(writer, material.thinFilmWeightTexture);
   WriteOptionalId(writer, material.thinFilmThicknessTexture);
   writer.Write(material.thinFilmThicknessMin);
   writer.Write(material.coatWeight);
   writer.Write(material.coatColor);
   writer.Write(material.coatRoughness);
   writer.Write(material.coatIor);
   writer.Write(material.coatDarkening);
   WriteOptionalId(writer, material.coatWeightTexture);
   WriteOptionalId(writer, material.coatRoughnessTexture);
   WriteOptionalId(writer, material.coatNormalTexture);
   writer.Write(material.coatNormalScale);
   writer.Write(material.fuzzWeight);
   writer.Write(material.fuzzColor);
   writer.Write(material.fuzzRoughness);
   WriteOptionalId(writer, material.fuzzColorTexture);
   WriteOptionalId(writer, material.fuzzRoughnessTexture);
   writer.Write(material.emissionLuminance);
   writer.Write(material.emissionColor);
   WriteOptionalId(writer, material.emissionColorTexture);
   writer.Write(material.geometryOpacity);
   writer.Write(static_cast<uint8_t>(material.isThinWalled));
   WriteOptionalId(writer, material.normalTexture);
   writer.Write(material.normalScale);
   writer.Write(material.tangentRotation);
   WriteOptionalId(writer, material.occlusionTexture);
   writer.Write(material.occlusionStrength);
   writer.Write(material.transmissionThickness);
   WriteOptionalId(writer, material.transmissionThicknessTexture);
   writer.Write(material.alphaMode);
   writer.Write(material.alphaCutoff);
   writer.Write(static_cast<uint8_t>(material.isDoubleSided));
   const MaterialGrid& grid = material.grid;
   writer.Write(static_cast<uint8_t>(grid.isEnabled));
   writer.Write(grid.space);
   writer.Write(grid.cellSize);
   writer.Write(grid.lineWidth);
   writer.Write(grid.lineColor);
   writer.Write(grid.subdivisions);
   writer.Write(grid.secondaryLineWidth);
   writer.Write(grid.secondaryStrength);
   writer.Write(grid.checkerStrength);
   writer.Write(grid.floorColor);
   writer.Write(grid.wallColor);
   writer.Write(grid.blendSharpness);
}


void
ReadData(BinaryReader& reader, MaterialAsset& material) {
   material.name = reader.ReadString();
   material.baseWeight = reader.Read<float>();
   material.baseColor = reader.Read<std::array<float, 3>>();
   material.baseMetalness = reader.Read<float>();
   material.baseDiffuseRoughness = reader.Read<float>();
   material.baseColorTexture = ReadOptionalId(reader);
   material.metalnessRoughnessTexture = ReadOptionalId(reader);
   material.specularWeight = reader.Read<float>();
   material.specularColor = reader.Read<std::array<float, 3>>();
   material.specularRoughness = reader.Read<float>();
   material.specularIor = reader.Read<float>();
   material.specularWeightTexture = ReadOptionalId(reader);
   material.specularColorTexture = ReadOptionalId(reader);
   material.specularRoughnessAnisotropy = reader.Read<float>();
   material.specularAnisotropyTexture = ReadOptionalId(reader);
   material.transmissionWeight = reader.Read<float>();
   material.transmissionColor = reader.Read<std::array<float, 3>>();
   material.transmissionDepth = reader.Read<float>();
   material.transmissionWeightTexture = ReadOptionalId(reader);
   material.thinFilmWeight = reader.Read<float>();
   material.thinFilmThickness = reader.Read<float>();
   material.thinFilmIor = reader.Read<float>();
   material.thinFilmWeightTexture = ReadOptionalId(reader);
   material.thinFilmThicknessTexture = ReadOptionalId(reader);
   material.thinFilmThicknessMin = reader.Read<float>();
   material.coatWeight = reader.Read<float>();
   material.coatColor = reader.Read<std::array<float, 3>>();
   material.coatRoughness = reader.Read<float>();
   material.coatIor = reader.Read<float>();
   material.coatDarkening = reader.Read<float>();
   material.coatWeightTexture = ReadOptionalId(reader);
   material.coatRoughnessTexture = ReadOptionalId(reader);
   material.coatNormalTexture = ReadOptionalId(reader);
   material.coatNormalScale = reader.Read<float>();
   material.fuzzWeight = reader.Read<float>();
   material.fuzzColor = reader.Read<std::array<float, 3>>();
   material.fuzzRoughness = reader.Read<float>();
   material.fuzzColorTexture = ReadOptionalId(reader);
   material.fuzzRoughnessTexture = ReadOptionalId(reader);
   material.emissionLuminance = reader.Read<float>();
   material.emissionColor = reader.Read<std::array<float, 3>>();
   material.emissionColorTexture = ReadOptionalId(reader);
   material.geometryOpacity = reader.Read<float>();
   material.isThinWalled = ReadFlag(reader);
   material.normalTexture = ReadOptionalId(reader);
   material.normalScale = reader.Read<float>();
   material.tangentRotation = reader.Read<float>();
   material.occlusionTexture = ReadOptionalId(reader);
   material.occlusionStrength = reader.Read<float>();
   material.transmissionThickness = reader.Read<float>();
   material.transmissionThicknessTexture = ReadOptionalId(reader);
   material.alphaMode = ReadEnum(reader, AlphaMode::Blend, "A material's alpha mode");
   material.alphaCutoff = reader.Read<float>();
   material.isDoubleSided = ReadFlag(reader);
   MaterialGrid& grid = material.grid;
   grid.isEnabled = ReadFlag(reader);
   grid.space = ReadEnum(reader, GridSpace::Object, "A material's grid space");
   grid.cellSize = reader.Read<float>();
   grid.lineWidth = reader.Read<float>();
   grid.lineColor = reader.Read<std::array<float, 3>>();
   grid.subdivisions = reader.Read<uint32_t>();
   grid.secondaryLineWidth = reader.Read<float>();
   grid.secondaryStrength = reader.Read<float>();
   grid.checkerStrength = reader.Read<float>();
   grid.floorColor = reader.Read<std::array<float, 3>>();
   grid.wallColor = reader.Read<std::array<float, 3>>();
   grid.blendSharpness = reader.Read<float>();
}


void
WriteSkin(BinaryWriter& writer, const MeshSkin& skin) {
   WriteId(writer, skin.skeleton);
   writer.WriteVector(skin.joints);
   writer.WriteCount(skin.inverseBindMatrices.size());
   for (const rtm::matrix3x4f& matrix : skin.inverseBindMatrices) {
      WriteMatrix(writer, matrix);
   }
   // SkinVertex has no padding (four 16-bit joints, then four floats), so it is written as
   // it is.
   static_assert(sizeof(SkinVertex) == 4 * sizeof(uint16_t) + 4 * sizeof(float));
   writer.WriteVector(skin.vertices);
}


// Skinning reads these joints and vertices on the GPU, so they are checked here, once, like a
// submesh's ranges.
MeshSkin
ReadSkin(BinaryReader& reader, const std::size_t vertexCount) {
   MeshSkin skin;
   skin.skeleton = ReadId(reader);
   skin.joints = reader.ReadVector<uint16_t>();
   skin.inverseBindMatrices.resize(reader.ReadCount(s_MatrixSize));
   for (rtm::matrix3x4f& matrix : skin.inverseBindMatrices) {
      matrix = ReadMatrix(reader);
   }
   skin.vertices = reader.ReadVector<SkinVertex>();
   if (skin.inverseBindMatrices.size() != skin.joints.size()) {
      throw std::runtime_error(std::format("Corrupt data: a skin with {} joints and {} inverse bind matrices", skin.joints.size(), skin.inverseBindMatrices.size()));
   }
   if (skin.vertices.size() != vertexCount) {
      throw std::runtime_error(std::format("Corrupt data: {} skinned vertices for a mesh of {}", skin.vertices.size(), vertexCount));
   }
   for (const SkinVertex& vertex : skin.vertices) {
      for (const uint16_t joint : vertex.joints) {
         CheckIndex(joint, skin.joints.size(), "skin joint");
      }
   }
   return skin;
}


void
WriteData(BinaryWriter& writer, const MeshAsset& mesh) {
   writer.WriteString(mesh.name);
   // MeshVertex has no padding (it is all floats), so vertices are written as they are.
   writer.WriteVector(mesh.vertices);
   writer.WriteVector(mesh.indices);
   writer.WriteCount(mesh.submeshes.size());
   for (const MeshSubmesh& submesh : mesh.submeshes) {
      writer.Write(submesh.firstIndex);
      writer.Write(submesh.indexCount);
      writer.Write(submesh.baseVertex);
      writer.Write(submesh.vertexCount);
      WriteOptionalId(writer, submesh.material);
      WriteBounds(writer, submesh.bounds);
      writer.WriteVector(submesh.lods);
      writer.WriteVector(submesh.shadowLods);
   }
   WriteBounds(writer, mesh.bounds);
   writer.Write(static_cast<uint8_t>(mesh.skin.has_value()));
   if (mesh.skin) {
      WriteSkin(writer, *mesh.skin);
   }
}


void
ReadData(BinaryReader& reader, MeshAsset& mesh) {
   mesh.name = reader.ReadString();
   mesh.vertices = reader.ReadVector<MeshVertex>();
   mesh.indices = reader.ReadVector<uint32_t>();
   mesh.submeshes.resize(reader.ReadCount(s_MinSubmeshSize));
   for (MeshSubmesh& submesh : mesh.submeshes) {
      submesh.firstIndex = reader.Read<uint32_t>();
      submesh.indexCount = reader.Read<uint32_t>();
      submesh.baseVertex = reader.Read<uint32_t>();
      submesh.vertexCount = reader.Read<uint32_t>();
      submesh.material = ReadOptionalId(reader);
      submesh.bounds = ReadBounds(reader);
      submesh.lods = reader.ReadVector<MeshLod>();
      submesh.shadowLods = reader.ReadVector<MeshLod>();

      // A renderer draws these ranges straight from GPU buffers, where reading out of
      // range is undefined behaviour, so they are checked here, once, at load.
      if (std::size_t{submesh.baseVertex} + submesh.vertexCount > mesh.vertices.size()) {
         throw std::runtime_error("Corrupt data: a submesh's range is outside the mesh's vertices");
      }
      const auto checkIndices = [&](const uint32_t firstIndex, const uint32_t indexCount) {
         if (std::size_t{firstIndex} + indexCount > mesh.indices.size()) {
            throw std::runtime_error("Corrupt data: a submesh's range is outside the mesh's indices");
         }
         for (uint32_t i = firstIndex; i < firstIndex + indexCount; ++i) {
            CheckIndex(mesh.indices[i], submesh.vertexCount, "vertex index");
         }
      };
      checkIndices(submesh.firstIndex, submesh.indexCount);
      for (const std::vector<MeshLod>* lods : {&submesh.lods, &submesh.shadowLods}) {
         for (const MeshLod& lod : *lods) {
            checkIndices(lod.firstIndex, lod.indexCount);
         }
      }
   }
   mesh.bounds = ReadBounds(reader);
   if (ReadFlag(reader)) {
      mesh.skin = ReadSkin(reader, mesh.vertices.size());
   }
}


void
WriteData(BinaryWriter& writer, const ModelAsset& model) {
   writer.WriteString(model.name);
   writer.WriteCount(model.nodes.size());
   for (const ModelNode& node : model.nodes) {
      writer.WriteString(node.name);
      WriteTransform(writer, node.localTransform);
      WriteOptionalId(writer, node.mesh);
      writer.Write(static_cast<uint8_t>(node.light.has_value()));
      if (node.light) {
         WriteLight(writer, *node.light);
      }
      WriteOptionalIndex(writer, node.skeleton);
      WriteOptionalIndex(writer, node.parent);
      writer.WriteVector(node.children);
   }
   writer.WriteVector(model.rootNodes);
   writer.WriteCount(model.skeletons.size());
   for (const ModelSkeleton& skeleton : model.skeletons) {
      WriteId(writer, skeleton.skeleton);
      writer.WriteVector(skeleton.jointNodes);
      writer.WriteVector(skeleton.clips);
   }
}


void
ReadData(BinaryReader& reader, ModelAsset& model) {
   model.name = reader.ReadString();
   model.nodes.resize(reader.ReadCount(s_MinNodeSize));
   for (ModelNode& node : model.nodes) {
      node.name = reader.ReadString();
      node.localTransform = ReadTransform(reader);
      node.mesh = ReadOptionalId(reader);
      if (ReadFlag(reader)) {
         node.light = ReadLight(reader);
      }
      node.skeleton = ReadOptionalIndex(reader);
      node.parent = ReadOptionalIndex(reader);
      node.children = reader.ReadVector<uint32_t>();
   }
   model.rootNodes = reader.ReadVector<uint32_t>();
   model.skeletons.resize(reader.ReadCount(s_MinModelSkeletonSize));
   for (ModelSkeleton& skeleton : model.skeletons) {
      skeleton.skeleton = ReadId(reader);
      skeleton.jointNodes = reader.ReadVector<uint32_t>();
      for (const uint32_t node : skeleton.jointNodes) {
         CheckIndex(node, model.nodes.size(), "joint node");
      }
      skeleton.clips = reader.ReadVector<AssetId>();
   }

   for (const ModelNode& node : model.nodes) {
      if (node.skeleton) {
         CheckIndex(*node.skeleton, model.skeletons.size(), "skeleton");
      }
      if (node.parent) {
         CheckIndex(*node.parent, model.nodes.size(), "parent node");
      }
      for (const uint32_t child : node.children) {
         CheckIndex(child, model.nodes.size(), "child node");
      }
   }
   for (const uint32_t root : model.rootNodes) {
      CheckIndex(root, model.nodes.size(), "root node");
   }
}


// The panorama's texels are 32-bit floats, written as they are: an HDR image is linear light
// without an upper limit, which 8-bit formats cannot hold. Half floats (or BC6H)
// would halve the file, and are where this should go once files get large; for now the
// importer keeps panoramas small instead (see AssetDatabase.cpp).
void
WriteData(BinaryWriter& writer, const EnvironmentAsset& environment) {
   writer.WriteString(environment.name);
   writer.Write(environment.panorama.width);
   writer.Write(environment.panorama.height);
   writer.WriteVector(environment.panorama.texels);
}


void
ReadData(BinaryReader& reader, EnvironmentAsset& environment) {
   environment.name = reader.ReadString();
   HdrImageData& panorama = environment.panorama;
   panorama.width = reader.Read<uint32_t>();
   panorama.height = reader.Read<uint32_t>();
   panorama.texels = reader.ReadVector<float>();
   if (panorama.width == 0 || panorama.height == 0 || panorama.texels.size() != std::size_t{panorama.width} * panorama.height * 4) {
      throw std::runtime_error(std::format("Corrupt data: {} texel values for a {}x{} panorama", panorama.texels.size(), panorama.width, panorama.height));
   }
}


// Only what the skeleton was made from is written. Its derived data (model-space rest
// transforms, joint lengths) is computed again when it is read, which is cheap and keeps the
// file from holding two versions of the same thing that could disagree.
void
WriteData(BinaryWriter& writer, const SkeletonAsset& asset) {
   const Skeleton& skeleton = asset.skeleton;
   writer.WriteString(asset.name);
   writer.WriteCount(skeleton.GetJointCount());
   for (uint32_t i = 0; i < skeleton.GetJointCount(); ++i) {
      writer.WriteString(skeleton.GetJointNames()[i]);
      writer.Write(skeleton.GetParents()[i]);
      WriteTransform(writer, skeleton.GetRestPose()[i]);
   }
}


void
ReadData(BinaryReader& reader, SkeletonAsset& asset) {
   asset.name = reader.ReadString();
   const std::size_t jointCount = reader.ReadCount(s_MinJointSize);
   std::vector<std::string> names(jointCount);
   std::vector<uint16_t> parents(jointCount);
   std::vector<rtm::vqvf> restPose(jointCount);
   for (std::size_t i = 0; i < jointCount; ++i) {
      names[i] = reader.ReadString();
      parents[i] = reader.Read<uint16_t>();
      restPose[i] = ReadTransform(reader);
   }
   // The skeleton checks its own joint order.
   try {
      asset.skeleton = Skeleton(std::move(names), std::move(parents), std::move(restPose));
   } catch (const std::invalid_argument& e) {
      throw std::runtime_error(std::format("Corrupt data: {}", e.what()));
   }
}


// A clip's frames, as floats: four per rotation (x, y, z, w), three per translation and scale.
// Then its root track, seven floats a frame (rotation, then translation: its scale is always
// 1), its events, each a name and a time, whether it is additive, its warp windows, and its
// curves, each a name and its values. Its tracks' ranges, its events' times and the rest are checked
// by the clip itself when it is read.
void
WriteData(BinaryWriter& writer, const ClipAsset& asset) {
   const Clip& clip = asset.clip;
   writer.WriteString(asset.name);
   WriteId(writer, asset.skeleton);
   writer.Write(clip.GetDuration());
   writer.Write(clip.GetFrameCount());
   static_assert(sizeof(ClipJoint) == 6 * sizeof(uint32_t));
   writer.WriteVector(std::vector<ClipJoint>(clip.GetJoints().begin(), clip.GetJoints().end()));

   std::vector<std::array<float, 4>> rotations;
   rotations.reserve(clip.GetRotations().size());
   for (const rtm::quatf rotation : clip.GetRotations()) {
      rotations.push_back({rtm::quat_get_x(rotation), rtm::quat_get_y(rotation), rtm::quat_get_z(rotation), rtm::quat_get_w(rotation)});
   }
   writer.WriteVector(rotations);
   for (const std::span<const rtm::vector4f> vectors : {clip.GetTranslations(), clip.GetScales()}) {
      std::vector<std::array<float, 3>> values;
      values.reserve(vectors.size());
      for (const rtm::vector4f vector : vectors) {
         values.push_back({rtm::vector_get_x(vector), rtm::vector_get_y(vector), rtm::vector_get_z(vector)});
      }
      writer.WriteVector(values);
   }

   std::vector<std::array<float, 7>> rootMotion;
   rootMotion.reserve(clip.GetRootMotion().size());
   for (const rtm::vqvf& root : clip.GetRootMotion()) {
      const rtm::quatf r = root.rotation;
      const rtm::vector4f t = root.translation;
      rootMotion.push_back({rtm::quat_get_x(r), rtm::quat_get_y(r), rtm::quat_get_z(r), rtm::quat_get_w(r), rtm::vector_get_x(t), rtm::vector_get_y(t), rtm::vector_get_z(t)});
   }
   writer.WriteVector(rootMotion);

   writer.WriteCount(clip.GetEvents().size());
   for (const ClipEvent& event : clip.GetEvents()) {
      writer.WriteString(event.name);
      writer.Write(event.time);
   }
   writer.Write(static_cast<uint8_t>(clip.IsAdditive()));

   writer.WriteCount(clip.GetWarpWindows().size());
   for (const ClipWarpWindow& window : clip.GetWarpWindows()) {
      writer.WriteString(window.name);
      writer.Write(window.startTime);
      writer.Write(window.endTime);
      writer.Write(static_cast<uint8_t>(window.isTranslationWarped));
      writer.Write(static_cast<uint8_t>(window.isRotationWarped));
      writer.WriteString(window.contactJoint);
      for (const float value : window.contactOffset) {
         writer.Write(value);
      }
   }

   writer.WriteCount(clip.GetCurves().size());
   for (const ClipCurve& curve : clip.GetCurves()) {
      writer.WriteString(curve.name);
      writer.WriteVector(curve.values);
   }
}


void
ReadData(BinaryReader& reader, ClipAsset& asset) {
   asset.name = reader.ReadString();
   asset.skeleton = ReadId(reader);
   const auto duration = reader.Read<float>();
   const auto frameCount = reader.Read<uint32_t>();
   std::vector<ClipJoint> joints = reader.ReadVector<ClipJoint>();

   std::vector<rtm::quatf> rotations;
   for (const std::array<float, 4>& r : reader.ReadVector<std::array<float, 4>>()) {
      rotations.push_back(rtm::quat_set(r[0], r[1], r[2], r[3]));
   }
   const auto readVectors = [&] {
      std::vector<rtm::vector4f> vectors;
      for (const std::array<float, 3>& v : reader.ReadVector<std::array<float, 3>>()) {
         vectors.push_back(rtm::vector_set(v[0], v[1], v[2], 0.0f));
      }
      return vectors;
   };
   std::vector<rtm::vector4f> translations = readVectors();
   std::vector<rtm::vector4f> scales = readVectors();

   std::vector<rtm::vqvf> rootMotion;
   for (const std::array<float, 7>& r : reader.ReadVector<std::array<float, 7>>()) {
      rootMotion.push_back(rtm::vqv_set(rtm::quat_set(r[0], r[1], r[2], r[3]), rtm::vector_set(r[4], r[5], r[6], 0.0f), rtm::vector_set(1.0f)));
   }

   // An event is at least its name's length and its time.
   std::vector<ClipEvent> events(reader.ReadCount(sizeof(uint32_t) + sizeof(float)));
   for (ClipEvent& event : events) {
      event.name = reader.ReadString();
      event.time = reader.Read<float>();
   }
   const bool isAdditive = ReadFlag(reader);

   // A warp window is at least its name's length, its two times, its two flags, its contact
   // joint's name's length and its contact offset.
   std::vector<ClipWarpWindow> warpWindows(reader.ReadCount(sizeof(uint32_t) + 2 * sizeof(float) + 2 + sizeof(uint32_t) + 3 * sizeof(float)));
   for (ClipWarpWindow& window : warpWindows) {
      window.name = reader.ReadString();
      window.startTime = reader.Read<float>();
      window.endTime = reader.Read<float>();
      window.isTranslationWarped = ReadFlag(reader);
      window.isRotationWarped = ReadFlag(reader);
      window.contactJoint = reader.ReadString();
      for (float& value : window.contactOffset) {
         value = reader.Read<float>();
      }
   }

   // A curve is at least its name's length and its number of values.
   std::vector<ClipCurve> curves(reader.ReadCount(2 * sizeof(uint32_t)));
   for (ClipCurve& curve : curves) {
      curve.name = reader.ReadString();
      curve.values = reader.ReadVector<float>();
   }

   // The clip checks its own tracks and events.
   try {
      asset.clip = Clip(duration, frameCount, std::move(joints), std::move(rotations), std::move(translations), std::move(scales), std::move(rootMotion), std::move(events), isAdditive, std::move(warpWindows), std::move(curves));
   } catch (const std::invalid_argument& e) {
      throw std::runtime_error(std::format("Corrupt data: {}", e.what()));
   }
}


// A compiled graph's nodes, each written field by field (kind, clip, value slot, sync slot,
// mirror slot, state index, whether it loops, its two input nodes, its mask slot, its blend space, its state
// machine, its IK, its One Shot, whether its pose is additive, and the path of the authored node it came from), then
// its root, its clip slots' ids, its graph inputs (name, type, default value, limits and unit),
// its constants, its clip inputs' names, its mask slots' ids, its blend spaces (input nodes,
// positions, points, Y slot and unsynchronised samples) and its state machines (states, each its
// pose node, transition range, name and source path; transitions; condition groups; conditions;
// entry and the range of its choices), its IKs
// (solver, joint names, position, rotation and pole values, axes, offset and settings), its target
// inputs' names, its Vector3 and Quaternion inputs (name, type, default value and slot) and its
// Target Transforms (target and slots), and its One Shots (trigger slot, blend durations and
// whether additive). A blend
// space's triangulation is not written: the graph works it out again from the points when it is
// read. The graph checks its own indices when it is read.
void
WriteData(BinaryWriter& writer, const AnimationGraphAsset& asset) {
   const CompiledAnimationGraph& graph = asset.graph;
   writer.WriteString(asset.name);
   WriteId(writer, asset.skeleton);
   writer.WriteCount(graph.GetNodes().size());
   for (const AnimationGraphNode& node : graph.GetNodes()) {
      writer.Write(node.kind);
      writer.Write(node.clip);
      writer.Write(node.value);
      writer.Write(node.sync);
      writer.Write(node.mirror);
      writer.Write(node.state);
      writer.Write(static_cast<uint8_t>(node.isLooping));
      writer.Write(node.inputs);
      writer.Write(node.mask);
      writer.Write(node.blendSpace);
      writer.Write(node.stateMachine);
      writer.Write(node.ik);
      writer.Write(node.oneShot);
      writer.Write(static_cast<uint8_t>(node.isAdditive));
      writer.WriteVector(node.source);
   }
   writer.Write(graph.GetRoot());
   writer.WriteCount(graph.GetClips().size());
   for (const AssetId clip : graph.GetClips()) {
      WriteId(writer, clip);
   }
   writer.WriteCount(graph.GetInputs().size());
   for (const AnimationGraphInput& input : graph.GetInputs()) {
      writer.WriteString(input.name);
      writer.Write(input.type);
      writer.Write(input.defaultValue);
      writer.Write(input.min);
      writer.Write(input.max);
      writer.WriteString(input.unit);
   }
   writer.WriteVector(std::vector<float>(graph.GetConstants().begin(), graph.GetConstants().end()));
   writer.WriteCount(graph.GetClipInputs().size());
   for (const std::string& name : graph.GetClipInputs()) {
      writer.WriteString(name);
   }
   writer.WriteCount(graph.GetMasks().size());
   for (const AssetId mask : graph.GetMasks()) {
      WriteId(writer, mask);
   }
   writer.WriteCount(graph.GetBlendSpaces().size());
   for (const AnimationBlendSpace& blendSpace : graph.GetBlendSpaces()) {
      writer.WriteVector(blendSpace.inputs);
      writer.WriteVector(blendSpace.positions);
      writer.WriteVector(blendSpace.points);
      writer.Write(blendSpace.y);
      writer.WriteVector(blendSpace.unsynchronised);
   }
   writer.WriteCount(graph.GetStateMachines().size());
   for (const AnimationStateMachine& machine : graph.GetStateMachines()) {
      writer.WriteCount(machine.states.size());
      for (const AnimationMachineState& state : machine.states) {
         writer.Write(state.node);
         writer.Write(state.firstTransition);
         writer.Write(state.transitionCount);
         writer.WriteString(state.name);
         writer.WriteVector(state.source);
      }
      writer.WriteCount(machine.transitions.size());
      for (const AnimationStateTransition& transition : machine.transitions) {
         writer.Write(transition.target);
         writer.Write(transition.duration);
         writer.Write(static_cast<uint8_t>(transition.isSynchronised));
         writer.Write(static_cast<uint8_t>(transition.isAtEnd));
         writer.Write(static_cast<uint8_t>(transition.isInterruptible));
         writer.Write(static_cast<uint8_t>(transition.blend));
         writer.Write(transition.firstGroup);
         writer.Write(transition.groupCount);
      }
      writer.WriteCount(machine.groups.size());
      for (const AnimationConditionGroup& group : machine.groups) {
         writer.Write(group.firstCondition);
         writer.Write(group.conditionCount);
      }
      writer.WriteCount(machine.conditions.size());
      for (const AnimationTransitionCondition& condition : machine.conditions) {
         writer.Write(condition.value);
         writer.Write(condition.test);
         writer.Write(condition.threshold);
      }
      writer.Write(machine.entry);
      writer.Write(machine.firstAnyStateTransition);
      writer.Write(machine.anyStateTransitionCount);
      writer.Write(machine.firstEntryTransition);
      writer.Write(machine.entryTransitionCount);
   }
   writer.WriteCount(graph.GetIKs().size());
   for (const AnimationIK& ik : graph.GetIKs()) {
      writer.Write(ik.solver);
      writer.WriteCount(ik.joints.size());
      for (const std::string& joint : ik.joints) {
         writer.WriteString(joint);
      }
      for (const AnimationIKValue& value : {ik.position, ik.rotation, ik.pole}) {
         writer.Write(value.slot);
         writer.Write(value.target);
      }
      writer.Write(ik.targetRotationWeight);
      writer.Write(ik.aimAxis);
      writer.Write(ik.upAxis);
      writer.Write(ik.offset);
      writer.Write(ik.maxAngle);
      writer.Write(ik.chainWeight);
      writer.Write(ik.iterations);
      writer.Write(ik.tolerance);
      writer.Write(ik.maxStepAngle);
      writer.Write(ik.damping);
      writer.Write(ik.rotationWeight);
      writer.Write(static_cast<uint8_t>(ik.isLimited));
   }
   writer.WriteCount(graph.GetTargetInputs().size());
   for (const std::string& name : graph.GetTargetInputs()) {
      writer.WriteString(name);
   }
   writer.WriteCount(graph.GetVectorInputs().size());
   for (const AnimationVectorInput& input : graph.GetVectorInputs()) {
      writer.WriteString(input.name);
      writer.Write(input.type);
      writer.Write(input.defaultValue);
      writer.Write(input.slot);
   }
   writer.WriteCount(graph.GetTargetTransforms().size());
   for (const AnimationTargetTransform& transform : graph.GetTargetTransforms()) {
      writer.Write(transform.target);
      writer.Write(transform.position);
      writer.Write(transform.rotation);
   }
   writer.WriteCount(graph.GetOneShots().size());
   for (const AnimationOneShot& oneShot : graph.GetOneShots()) {
      writer.Write(oneShot.trigger);
      writer.Write(oneShot.blendInDuration);
      writer.Write(oneShot.blendOutDuration);
      writer.Write(static_cast<uint8_t>(oneShot.isAdditive));
   }
   writer.WriteCount(graph.GetCurveSlots().size());
   for (const AnimationCurveSlot& curve : graph.GetCurveSlots()) {
      writer.WriteString(curve.name);
      writer.Write(curve.slot);
      writer.Write(curve.pose);
   }
}


void
ReadData(BinaryReader& reader, AnimationGraphAsset& asset) {
   asset.name = reader.ReadString();
   asset.skeleton = ReadId(reader);
   // A node is a byte of kind, thirteen uint32s, two flags and its source path's count.
   std::vector<AnimationGraphNode> nodes(reader.ReadCount(1 + 13 * sizeof(uint32_t) + 2 + sizeof(uint32_t)));
   for (AnimationGraphNode& node : nodes) {
      node.kind = ReadEnum(reader, AnimationNodeKind::OneShot, "An animation graph node's kind");
      node.clip = reader.Read<uint32_t>();
      node.value = reader.Read<uint32_t>();
      node.sync = reader.Read<uint32_t>();
      node.mirror = reader.Read<uint32_t>();
      node.state = reader.Read<uint32_t>();
      node.isLooping = ReadFlag(reader);
      node.inputs = reader.Read<std::array<uint32_t, 2>>();
      node.mask = reader.Read<uint32_t>();
      node.blendSpace = reader.Read<uint32_t>();
      node.stateMachine = reader.Read<uint32_t>();
      node.ik = reader.Read<uint32_t>();
      node.oneShot = reader.Read<uint32_t>();
      node.isAdditive = ReadFlag(reader);
      node.source = reader.ReadVector<NodeId>();
   }
   const auto root = reader.Read<uint32_t>();
   std::vector<AssetId> clips(reader.ReadCount(2 * sizeof(uint64_t)));
   for (AssetId& clip : clips) {
      clip = ReadId(reader);
   }
   // A graph input is at least its name's length, its type, its default value, its limits and
   // its unit's length.
   std::vector<AnimationGraphInput> inputs(reader.ReadCount(2 * sizeof(uint32_t) + 1 + 3 * sizeof(float)));
   for (AnimationGraphInput& input : inputs) {
      input.name = reader.ReadString();
      input.type = ReadEnum(reader, AnimationValueType::Trigger, "An animation graph input's type");
      input.defaultValue = reader.Read<float>();
      input.min = reader.Read<float>();
      input.max = reader.Read<float>();
      input.unit = reader.ReadString();
   }
   std::vector<float> constants = reader.ReadVector<float>();
   // A clip input is at least its name's length.
   std::vector<std::string> clipInputs(reader.ReadCount(sizeof(uint32_t)));
   for (std::string& name : clipInputs) {
      name = reader.ReadString();
   }
   std::vector<AssetId> masks(reader.ReadCount(2 * sizeof(uint64_t)));
   for (AssetId& mask : masks) {
      mask = ReadId(reader);
   }
   // A blend space is at least its three vectors' counts and its Y slot.
   std::vector<AnimationBlendSpace> blendSpaces(reader.ReadCount(5 * sizeof(uint32_t)));
   for (AnimationBlendSpace& blendSpace : blendSpaces) {
      blendSpace.inputs = reader.ReadVector<uint32_t>();
      blendSpace.positions = reader.ReadVector<float>();
      blendSpace.points = reader.ReadVector<std::array<float, 2>>();
      blendSpace.y = reader.Read<uint32_t>();
      blendSpace.unsynchronised = reader.ReadVector<uint32_t>();
   }
   // A state machine is at least its four arrays' counts, its entry and its entry choices' range.
   std::vector<AnimationStateMachine> stateMachines(reader.ReadCount(7 * sizeof(uint32_t)));
   for (AnimationStateMachine& machine : stateMachines) {
      // A state is at least three uint32s, its name's length and its source's count.
      machine.states.resize(reader.ReadCount(5 * sizeof(uint32_t)));
      for (AnimationMachineState& state : machine.states) {
         state.node = reader.Read<uint32_t>();
         state.firstTransition = reader.Read<uint32_t>();
         state.transitionCount = reader.Read<uint32_t>();
         state.name = reader.ReadString();
         state.source = reader.ReadVector<NodeId>();
      }
      // A transition is two uint32s, a float, three flags, a byte of blend and two uint32s more.
      machine.transitions.resize(reader.ReadCount(5 * sizeof(uint32_t) + 4));
      for (AnimationStateTransition& transition : machine.transitions) {
         transition.target = reader.Read<uint32_t>();
         transition.duration = reader.Read<float>();
         transition.isSynchronised = ReadFlag(reader);
         transition.isAtEnd = ReadFlag(reader);
         transition.isInterruptible = ReadFlag(reader);
         const auto blend = reader.Read<uint8_t>();
         if (blend > static_cast<uint8_t>(TransitionBlend::Inertialize)) {
            throw std::runtime_error(std::format("An animation graph transition has an unknown blend ({})", blend));
         }
         transition.blend = static_cast<TransitionBlend>(blend);
         transition.firstGroup = reader.Read<uint32_t>();
         transition.groupCount = reader.Read<uint32_t>();
      }
      machine.groups.resize(reader.ReadCount(2 * sizeof(uint32_t)));
      for (AnimationConditionGroup& group : machine.groups) {
         group.firstCondition = reader.Read<uint32_t>();
         group.conditionCount = reader.Read<uint32_t>();
      }
      // A condition is a uint32, a byte of test and a float.
      machine.conditions.resize(reader.ReadCount(2 * sizeof(uint32_t) + 1));
      for (AnimationTransitionCondition& condition : machine.conditions) {
         condition.value = reader.Read<uint32_t>();
         condition.test = ReadEnum(reader, TransitionTest::Less, "A transition condition's test");
         condition.threshold = reader.Read<float>();
      }
      machine.entry = reader.Read<uint32_t>();
      machine.firstAnyStateTransition = reader.Read<uint32_t>();
      machine.anyStateTransitionCount = reader.Read<uint32_t>();
      machine.firstEntryTransition = reader.Read<uint32_t>();
      machine.entryTransitionCount = reader.Read<uint32_t>();
   }
   // An IK is at least a byte of solver, its joints' count, seven uint32s of values, nine floats of
   // axes and offset, two floats, a uint32, four floats and a flag.
   std::vector<AnimationIK> iks(reader.ReadCount(2 + 9 * sizeof(uint32_t) + 15 * sizeof(float)));
   for (AnimationIK& ik : iks) {
      ik.solver = ReadEnum(reader, IKSolverKind::Dls, "An IK node's solver");
      // A joint is at least its name's length.
      ik.joints.resize(reader.ReadCount(sizeof(uint32_t)));
      for (std::string& joint : ik.joints) {
         joint = reader.ReadString();
      }
      for (AnimationIKValue* value : {&ik.position, &ik.rotation, &ik.pole}) {
         value->slot = reader.Read<uint32_t>();
         value->target = reader.Read<uint32_t>();
      }
      ik.targetRotationWeight = reader.Read<uint32_t>();
      ik.aimAxis = reader.Read<std::array<float, 3>>();
      ik.upAxis = reader.Read<std::array<float, 3>>();
      ik.offset = reader.Read<std::array<float, 3>>();
      ik.maxAngle = reader.Read<float>();
      ik.chainWeight = reader.Read<float>();
      ik.iterations = reader.Read<uint32_t>();
      ik.tolerance = reader.Read<float>();
      ik.maxStepAngle = reader.Read<float>();
      ik.damping = reader.Read<float>();
      ik.rotationWeight = reader.Read<float>();
      ik.isLimited = ReadFlag(reader);
   }
   std::vector<std::string> targetInputs(reader.ReadCount(sizeof(uint32_t)));
   for (std::string& name : targetInputs) {
      name = reader.ReadString();
   }
   // A Vector3 or Quaternion input is at least its name's length, its type, four floats and its
   // slot.
   std::vector<AnimationVectorInput> vectorInputs(reader.ReadCount(2 * sizeof(uint32_t) + 1 + 4 * sizeof(float)));
   for (AnimationVectorInput& input : vectorInputs) {
      input.name = reader.ReadString();
      input.type = ReadEnum(reader, AnimationVectorType::Quaternion, "An animation graph Vector3 or Quaternion input's type");
      input.defaultValue = reader.Read<std::array<float, 4>>();
      input.slot = reader.Read<uint32_t>();
   }
   std::vector<AnimationTargetTransform> targetTransforms(reader.ReadCount(3 * sizeof(uint32_t)));
   for (AnimationTargetTransform& transform : targetTransforms) {
      transform.target = reader.Read<uint32_t>();
      transform.position = reader.Read<uint32_t>();
      transform.rotation = reader.Read<uint32_t>();
   }
   // A One Shot is a uint32, two floats and a flag.
   std::vector<AnimationOneShot> oneShots(reader.ReadCount(sizeof(uint32_t) + 2 * sizeof(float) + 1));
   for (AnimationOneShot& oneShot : oneShots) {
      oneShot.trigger = reader.Read<uint32_t>();
      oneShot.blendInDuration = reader.Read<float>();
      oneShot.blendOutDuration = reader.Read<float>();
      oneShot.isAdditive = ReadFlag(reader);
   }
   // A curve is at least its name's length, its slot and its pose.
   std::vector<AnimationCurveSlot> curveSlots(reader.ReadCount(3 * sizeof(uint32_t)));
   for (AnimationCurveSlot& curve : curveSlots) {
      curve.name = reader.ReadString();
      curve.slot = reader.Read<uint32_t>();
      curve.pose = reader.Read<uint32_t>();
   }

   try {
      asset.graph = CompiledAnimationGraph(std::move(nodes), root, std::move(clips), std::move(inputs), std::move(constants), std::move(clipInputs), std::move(masks), std::move(blendSpaces), std::move(stateMachines), std::move(iks), std::move(targetInputs), std::move(vectorInputs), std::move(targetTransforms), std::move(oneShots), std::move(curveSlots));
   } catch (const std::invalid_argument& e) {
      throw std::runtime_error(std::format("Corrupt data: {}", e.what()));
   }
}


// A bone mask's skeleton, then its weights, each a joint's name and its weight, in the order of
// their names.
void
WriteData(BinaryWriter& writer, const BoneMaskAsset& asset) {
   writer.WriteString(asset.name);
   WriteId(writer, asset.skeleton);
   writer.WriteCount(asset.mask.weights.size());
   for (const auto& [joint, weight] : asset.mask.weights) {
      writer.WriteString(joint);
      writer.Write(weight);
   }
}


void
ReadData(BinaryReader& reader, BoneMaskAsset& asset) {
   asset.name = reader.ReadString();
   asset.skeleton = ReadId(reader);
   // A weight is at least its name's length and its value.
   const std::size_t count = reader.ReadCount(sizeof(uint32_t) + sizeof(float));
   for (std::size_t i = 0; i < count; ++i) {
      std::string joint = reader.ReadString();
      asset.mask.weights[std::move(joint)] = reader.Read<float>();
   }
}


// A ragdoll's skeleton, joint friction, relaxed spring and soft limits, then its bones in order,
// each its joint, its parent, its shape (every field, whatever the type, as the editor keeps
// them), its constraint (its cone axis as a flag and a vector, the vector zero if there is none)
// its relaxed rotation, its powered strength and whether it collides with the other bones.
void
WriteData(BinaryWriter& writer, const RagdollAsset& asset) {
   writer.WriteString(asset.name);
   WriteId(writer, asset.skeleton);
   writer.Write(asset.ragdoll.jointFriction);
   writer.Write(asset.ragdoll.relaxedHertz);
   writer.Write(asset.ragdoll.relaxedDampingRatio);
   writer.Write(asset.ragdoll.limitFriction);
   writer.Write(asset.ragdoll.softLimitAngle);
   writer.Write(asset.ragdoll.poweredHertz);
   writer.Write(asset.ragdoll.poweredDampingRatio);
   writer.WriteCount(asset.ragdoll.bones.size());
   for (const RagdollBone& bone : asset.ragdoll.bones) {
      writer.WriteString(bone.joint);
      writer.WriteString(bone.parent);
      const RagdollShape& shape = bone.shape;
      writer.Write(shape.type);
      writer.Write(shape.center);
      writer.Write(shape.axis);
      writer.Write(shape.radius);
      writer.Write(shape.halfLength);
      writer.Write(shape.halfExtents);
      writer.Write(shape.rotation);
      writer.Write(shape.density);
      const RagdollJoint& joint = bone.constraint;
      writer.Write(joint.type);
      writer.Write(joint.axis);
      writer.Write(joint.coneAngle);
      writer.Write(joint.lowerTwistAngle);
      writer.Write(joint.upperTwistAngle);
      writer.Write(joint.lowerAngle);
      writer.Write(joint.upperAngle);
      writer.Write(static_cast<uint8_t>(joint.coneAxis.has_value()));
      writer.Write(joint.coneAxis.value_or(std::array<float, 3>{}));
      writer.Write(bone.relaxedRotation);
      writer.Write(bone.poweredStrength);
      writer.Write(static_cast<uint8_t>(bone.isSelfColliding));
   }
}


void
ReadData(BinaryReader& reader, RagdollAsset& asset) {
   asset.name = reader.ReadString();
   asset.skeleton = ReadId(reader);
   asset.ragdoll.jointFriction = reader.Read<float>();
   asset.ragdoll.relaxedHertz = reader.Read<float>();
   asset.ragdoll.relaxedDampingRatio = reader.Read<float>();
   asset.ragdoll.limitFriction = reader.Read<float>();
   asset.ragdoll.softLimitAngle = reader.Read<float>();
   asset.ragdoll.poweredHertz = reader.Read<float>();
   asset.ragdoll.poweredDampingRatio = reader.Read<float>();
   // A bone is at least its two names' lengths, two enumerators, two flags and 32 floats.
   asset.ragdoll.bones.resize(reader.ReadCount(2 * sizeof(uint32_t) + 4 + 32 * sizeof(float)));
   for (RagdollBone& bone : asset.ragdoll.bones) {
      bone.joint = reader.ReadString();
      bone.parent = reader.ReadString();
      RagdollShape& shape = bone.shape;
      shape.type = ReadEnum(reader, RagdollShapeType::Box, "A ragdoll bone's shape type");
      shape.center = reader.Read<std::array<float, 3>>();
      shape.axis = reader.Read<std::array<float, 3>>();
      shape.radius = reader.Read<float>();
      shape.halfLength = reader.Read<float>();
      shape.halfExtents = reader.Read<std::array<float, 3>>();
      shape.rotation = reader.Read<std::array<float, 4>>();
      shape.density = reader.Read<float>();
      RagdollJoint& joint = bone.constraint;
      joint.type = ReadEnum(reader, RagdollJointType::Hinge, "A ragdoll bone's constraint type");
      joint.axis = reader.Read<std::array<float, 3>>();
      joint.coneAngle = reader.Read<float>();
      joint.lowerTwistAngle = reader.Read<float>();
      joint.upperTwistAngle = reader.Read<float>();
      joint.lowerAngle = reader.Read<float>();
      joint.upperAngle = reader.Read<float>();
      const bool hasConeAxis = ReadFlag(reader);
      const auto coneAxis = reader.Read<std::array<float, 3>>();
      if (hasConeAxis) {
         joint.coneAxis = coneAxis;
      }
      bone.relaxedRotation = reader.Read<std::array<float, 4>>();
      bone.poweredStrength = reader.Read<float>();
      bone.isSelfColliding = ReadFlag(reader);
   }
   // Checked again, as the physics world relies on it (a parent before its child, limits Box3D
   // accepts), and a damaged file should be reported rather than built.
   try {
      CheckRagdollDefinition(asset.ragdoll);
   } catch (const std::invalid_argument& e) {
      throw std::runtime_error(std::format("Corrupt data: {}", e.what()));
   }
}


// A scene's text, then the assets it refers to.
void
WriteData(BinaryWriter& writer, const SceneAsset& asset) {
   writer.WriteString(asset.name);
   writer.WriteString(asset.text);
   writer.WriteCount(asset.dependencies.size());
   for (const AssetId dependency : asset.dependencies) {
      WriteId(writer, dependency);
   }
}


void
ReadData(BinaryReader& reader, SceneAsset& asset) {
   asset.name = reader.ReadString();
   asset.text = reader.ReadString();
   const std::size_t count = reader.ReadCount(2 * sizeof(uint64_t));
   asset.dependencies.reserve(count);
   for (std::size_t i = 0; i < count; ++i) {
      asset.dependencies.push_back(ReadId(reader));
   }
}


// A prefab is compiled as a scene is (see PrefabAsset).
void
WriteData(BinaryWriter& writer, const PrefabAsset& asset) {
   WriteData(writer, SceneAsset{.name = asset.name, .text = asset.text, .dependencies = asset.dependencies});
}


void
ReadData(BinaryReader& reader, PrefabAsset& asset) {
   SceneAsset scene;
   ReadData(reader, scene);
   asset = {.name = std::move(scene.name), .text = std::move(scene.text), .dependencies = std::move(scene.dependencies)};
}


// The samples are written as they are, 16-bit and interleaved, so loading is one copy.
void
WriteData(BinaryWriter& writer, const AudioClipAsset& asset) {
   writer.WriteString(asset.name);
   writer.Write(asset.clip.sampleRate);
   writer.Write(asset.clip.channelCount);
   writer.WriteVector(asset.clip.samples);
}


void
ReadData(BinaryReader& reader, AudioClipAsset& asset) {
   asset.name = reader.ReadString();
   AudioClip& clip = asset.clip;
   clip.sampleRate = reader.Read<uint32_t>();
   clip.channelCount = reader.Read<uint32_t>();
   clip.samples = reader.ReadVector<int16_t>();
   if (clip.sampleRate == 0 || clip.channelCount < 1 || clip.channelCount > 2 || clip.samples.size() % clip.channelCount != 0) {
      throw std::runtime_error(std::format("Corrupt data: {} samples for an audio clip of {} channels at {} Hz", clip.samples.size(), clip.channelCount, clip.sampleRate));
   }
}


// The glyphs and kerning pairs are written as they are, as is the atlas with its mip levels, so
// loading is a few copies.
void
WriteData(BinaryWriter& writer, const FontAsset& asset) {
   const Font& font = asset.font;
   writer.WriteString(asset.name);
   writer.Write(font.ascender);
   writer.Write(font.descender);
   writer.Write(font.lineHeight);
   writer.Write(font.distanceRange);
   writer.Write(font.atlasWidth);
   writer.Write(font.atlasHeight);
   writer.Write(font.atlasMipCount);
   writer.WriteVector(font.atlas);
   writer.WriteVector(font.glyphs);
   writer.Write(font.missingGlyph);
   writer.WriteVector(font.kerning);
}


void
ReadData(BinaryReader& reader, FontAsset& asset) {
   static_assert(std::is_trivially_copyable_v<FontGlyph> && sizeof(FontGlyph) == 32, "FontGlyph is written as it is, so must have no padding");
   static_assert(std::is_trivially_copyable_v<FontKerning> && sizeof(FontKerning) == 12, "FontKerning is written as it is, so must have no padding");
   asset.name = reader.ReadString();
   Font& font = asset.font;
   font.ascender = reader.Read<float>();
   font.descender = reader.Read<float>();
   font.lineHeight = reader.Read<float>();
   font.distanceRange = reader.Read<float>();
   font.atlasWidth = reader.Read<uint32_t>();
   font.atlasHeight = reader.Read<uint32_t>();
   font.atlasMipCount = reader.Read<uint32_t>();
   font.atlas = reader.ReadVector<std::byte>();
   font.glyphs = reader.ReadVector<FontGlyph>();
   font.missingGlyph = reader.Read<FontGlyph>();
   font.kerning = reader.ReadVector<FontKerning>();

   // The atlas holds every level, each half the size of the one above (see FontImport.cpp).
   std::size_t atlasSize = 0;
   for (uint32_t level = 0; level < font.atlasMipCount && level < 32; ++level) {
      atlasSize += std::size_t{std::max(font.atlasWidth >> level, 1u)} * std::max(font.atlasHeight >> level, 1u);
   }
   if (font.atlasMipCount < 1 || font.atlasMipCount > 16 || font.atlas.size() != atlasSize) {
      throw std::runtime_error(std::format("Corrupt data: {} bytes for a font atlas of {} x {} texels with {} levels", font.atlas.size(), font.atlasWidth, font.atlasHeight, font.atlasMipCount));
   }
   const auto isInAtlas = [&](const FontGlyph& glyph) {
      return glyph.atlasLeft <= glyph.atlasRight && glyph.atlasRight <= font.atlasWidth && glyph.atlasTop <= glyph.atlasBottom && glyph.atlasBottom <= font.atlasHeight;
   };
   if (!isInAtlas(font.missingGlyph) || !std::ranges::all_of(font.glyphs, isInAtlas)) {
      throw std::runtime_error("Corrupt data: a glyph lies outside its font's atlas");
   }
   if (!std::ranges::is_sorted(font.glyphs, {}, &FontGlyph::codepoint)) {
      throw std::runtime_error("Corrupt data: a font's glyphs are not in order");
   }
}


// The hull and triangles are Box3D's own blocks, written as they are (see CollisionMesh), so loading
// is two copies.
void
WriteData(BinaryWriter& writer, const CollisionMeshAsset& asset) {
   writer.WriteString(asset.name);
   writer.Write(asset.mesh.boundsMin);
   writer.Write(asset.mesh.boundsMax);
   writer.WriteVector(asset.mesh.hull);
   writer.WriteVector(asset.mesh.triangles);
}


void
ReadData(BinaryReader& reader, CollisionMeshAsset& asset) {
   asset.name = reader.ReadString();
   asset.mesh.boundsMin = reader.Read<std::array<float, 3>>();
   asset.mesh.boundsMax = reader.Read<std::array<float, 3>>();
   asset.mesh.hull = reader.ReadVector<std::byte>();
   asset.mesh.triangles = reader.ReadVector<std::byte>();
   CheckCollisionMesh(asset.mesh);
}


template<typename T>
std::vector<std::byte>
Serialize(const AssetId id, const T& asset) {
   BinaryWriter writer;
   WriteHeader(writer, AssetTraits<T>::Type, id);
   WriteData(writer, asset);
   return writer.TakeData();
}

}


uint32_t
GetAssetFileVersion() {
   return s_AssetFileVersion;
}


std::filesystem::path
GetCompiledAssetPath(const std::filesystem::path& directory, const AssetId id) {
   const std::string name = std::format("{}", id);
   return directory / name.substr(0, 2) / (name + std::string(CompiledAssetExtension));
}


std::string
GetPackedAssetName(const AssetId id) {
   return std::format("{}", id);
}


std::vector<std::byte>
SerializeAsset(const AssetId id, const TextureAsset& asset) {
   return Serialize(id, asset);
}


std::vector<std::byte>
SerializeAsset(const AssetId id, const MaterialAsset& asset) {
   return Serialize(id, asset);
}


std::vector<std::byte>
SerializeAsset(const AssetId id, const MeshAsset& asset) {
   return Serialize(id, asset);
}


std::vector<std::byte>
SerializeAsset(const AssetId id, const ModelAsset& asset) {
   return Serialize(id, asset);
}


std::vector<std::byte>
SerializeAsset(const AssetId id, const EnvironmentAsset& asset) {
   return Serialize(id, asset);
}


std::vector<std::byte>
SerializeAsset(const AssetId id, const ClipAsset& asset) {
   return Serialize(id, asset);
}


std::vector<std::byte>
SerializeAsset(const AssetId id, const SkeletonAsset& asset) {
   return Serialize(id, asset);
}


std::vector<std::byte>
SerializeAsset(const AssetId id, const AnimationGraphAsset& asset) {
   return Serialize(id, asset);
}


std::vector<std::byte>
SerializeAsset(const AssetId id, const BoneMaskAsset& asset) {
   return Serialize(id, asset);
}


std::vector<std::byte>
SerializeAsset(const AssetId id, const RagdollAsset& asset) {
   return Serialize(id, asset);
}


std::vector<std::byte>
SerializeAsset(const AssetId id, const SceneAsset& asset) {
   return Serialize(id, asset);
}


std::vector<std::byte>
SerializeAsset(const AssetId id, const PrefabAsset& asset) {
   return Serialize(id, asset);
}


std::vector<std::byte>
SerializeAsset(const AssetId id, const AudioClipAsset& asset) {
   return Serialize(id, asset);
}


std::vector<std::byte>
SerializeAsset(const AssetId id, const FontAsset& asset) {
   return Serialize(id, asset);
}


std::vector<std::byte>
SerializeAsset(const AssetId id, const CollisionMeshAsset& asset) {
   return Serialize(id, asset);
}


template<typename T>
T
DeserializeAsset(const std::span<const std::byte> data, const AssetId id) {
   BinaryReader reader(data);
   ReadHeader(reader, AssetTraits<T>::Type, id);
   T asset;
   ReadData(reader, asset);
   if (!reader.IsAtEnd()) {
      throw std::runtime_error(std::format("Corrupt data: {} unexpected bytes after the asset", reader.GetRemainingSize()));
   }
   return asset;
}


template<typename T>
void
WriteAssetFile(const std::filesystem::path& directory, const AssetId id, const T& asset) {
   const std::filesystem::path path = GetCompiledAssetPath(directory, id);
   std::filesystem::create_directories(path.parent_path());
   Filesystem::WriteFile(path, SerializeAsset(id, asset));
}


template<typename T>
T
ReadAssetFile(const std::filesystem::path& directory, const AssetId id) {
   const std::filesystem::path path = GetCompiledAssetPath(directory, id);
   try {
      return DeserializeAsset<T>(Filesystem::ReadBinaryFile(path), id);
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to load {} {}: {}", GetAssetTypeName(AssetTraits<T>::Type), id, e.what()));
   }
}


template<typename T>
T
ReadAssetFile(const PackFile& pack, const AssetId id) {
   try {
      const std::optional<std::span<const std::byte>> data = pack.Find(GetPackedAssetName(id));
      if (!data) {
         throw std::runtime_error(std::format("'{}' does not hold it", Filesystem::ToUtf8(pack.GetPath())));
      }
      return DeserializeAsset<T>(*data, id);
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to load {} {}: {}", GetAssetTypeName(AssetTraits<T>::Type), id, e.what()));
   }
}


// The description comes before the texels, so the first few kilobytes of the file hold it, unless
// the texture has an unusually long name.
TextureAsset
ReadTextureDescription(const std::filesystem::path& directory, const AssetId id) {
   constexpr std::size_t s_PrefixSize = 64 * 1024;
   const std::filesystem::path path = GetCompiledAssetPath(directory, id);
   try {
      std::ifstream file(path, std::ios::binary);
      if (!file) {
         throw std::runtime_error(std::format("Failed to open file '{}'", Filesystem::ToUtf8(path)));
      }
      std::vector<std::byte> prefix(s_PrefixSize);
      file.read(reinterpret_cast<char*>(prefix.data()), static_cast<std::streamsize>(prefix.size()));
      prefix.resize(static_cast<std::size_t>(file.gcount()));
      BinaryReader reader(prefix);
      ReadHeader(reader, AssetType::Texture, id);
      TextureAsset texture;
      ReadTextureDescription(reader, texture);
      return texture;
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to load texture {}: {}", id, e.what()));
   }
}


// The templates are defined here, so they are instantiated here for every asset type.
template TextureAsset DeserializeAsset<TextureAsset>(std::span<const std::byte>, AssetId);
template MaterialAsset DeserializeAsset<MaterialAsset>(std::span<const std::byte>, AssetId);
template MeshAsset DeserializeAsset<MeshAsset>(std::span<const std::byte>, AssetId);
template ModelAsset DeserializeAsset<ModelAsset>(std::span<const std::byte>, AssetId);
template EnvironmentAsset DeserializeAsset<EnvironmentAsset>(std::span<const std::byte>, AssetId);
template SkeletonAsset DeserializeAsset<SkeletonAsset>(std::span<const std::byte>, AssetId);
template ClipAsset DeserializeAsset<ClipAsset>(std::span<const std::byte>, AssetId);
template AnimationGraphAsset DeserializeAsset<AnimationGraphAsset>(std::span<const std::byte>, AssetId);
template BoneMaskAsset DeserializeAsset<BoneMaskAsset>(std::span<const std::byte>, AssetId);
template RagdollAsset DeserializeAsset<RagdollAsset>(std::span<const std::byte>, AssetId);
template SceneAsset DeserializeAsset<SceneAsset>(std::span<const std::byte>, AssetId);
template PrefabAsset DeserializeAsset<PrefabAsset>(std::span<const std::byte>, AssetId);
template AudioClipAsset DeserializeAsset<AudioClipAsset>(std::span<const std::byte>, AssetId);
template FontAsset DeserializeAsset<FontAsset>(std::span<const std::byte>, AssetId);
template CollisionMeshAsset DeserializeAsset<CollisionMeshAsset>(std::span<const std::byte>, AssetId);

template void WriteAssetFile<TextureAsset>(const std::filesystem::path&, AssetId, const TextureAsset&);
template void WriteAssetFile<MaterialAsset>(const std::filesystem::path&, AssetId, const MaterialAsset&);
template void WriteAssetFile<MeshAsset>(const std::filesystem::path&, AssetId, const MeshAsset&);
template void WriteAssetFile<ModelAsset>(const std::filesystem::path&, AssetId, const ModelAsset&);
template void WriteAssetFile<EnvironmentAsset>(const std::filesystem::path&, AssetId, const EnvironmentAsset&);
template void WriteAssetFile<SkeletonAsset>(const std::filesystem::path&, AssetId, const SkeletonAsset&);
template void WriteAssetFile<ClipAsset>(const std::filesystem::path&, AssetId, const ClipAsset&);
template void WriteAssetFile<AnimationGraphAsset>(const std::filesystem::path&, AssetId, const AnimationGraphAsset&);
template void WriteAssetFile<BoneMaskAsset>(const std::filesystem::path&, AssetId, const BoneMaskAsset&);
template void WriteAssetFile<RagdollAsset>(const std::filesystem::path&, AssetId, const RagdollAsset&);
template void WriteAssetFile<SceneAsset>(const std::filesystem::path&, AssetId, const SceneAsset&);
template void WriteAssetFile<PrefabAsset>(const std::filesystem::path&, AssetId, const PrefabAsset&);
template void WriteAssetFile<AudioClipAsset>(const std::filesystem::path&, AssetId, const AudioClipAsset&);
template void WriteAssetFile<FontAsset>(const std::filesystem::path&, AssetId, const FontAsset&);
template void WriteAssetFile<CollisionMeshAsset>(const std::filesystem::path&, AssetId, const CollisionMeshAsset&);

template TextureAsset ReadAssetFile<TextureAsset>(const std::filesystem::path&, AssetId);
template MaterialAsset ReadAssetFile<MaterialAsset>(const std::filesystem::path&, AssetId);
template MeshAsset ReadAssetFile<MeshAsset>(const std::filesystem::path&, AssetId);
template ModelAsset ReadAssetFile<ModelAsset>(const std::filesystem::path&, AssetId);
template EnvironmentAsset ReadAssetFile<EnvironmentAsset>(const std::filesystem::path&, AssetId);
template SkeletonAsset ReadAssetFile<SkeletonAsset>(const std::filesystem::path&, AssetId);
template ClipAsset ReadAssetFile<ClipAsset>(const std::filesystem::path&, AssetId);
template AnimationGraphAsset ReadAssetFile<AnimationGraphAsset>(const std::filesystem::path&, AssetId);
template BoneMaskAsset ReadAssetFile<BoneMaskAsset>(const std::filesystem::path&, AssetId);
template RagdollAsset ReadAssetFile<RagdollAsset>(const std::filesystem::path&, AssetId);
template SceneAsset ReadAssetFile<SceneAsset>(const std::filesystem::path&, AssetId);
template PrefabAsset ReadAssetFile<PrefabAsset>(const std::filesystem::path&, AssetId);
template AudioClipAsset ReadAssetFile<AudioClipAsset>(const std::filesystem::path&, AssetId);
template FontAsset ReadAssetFile<FontAsset>(const std::filesystem::path&, AssetId);
template CollisionMeshAsset ReadAssetFile<CollisionMeshAsset>(const std::filesystem::path&, AssetId);

template TextureAsset ReadAssetFile<TextureAsset>(const PackFile&, AssetId);
template MaterialAsset ReadAssetFile<MaterialAsset>(const PackFile&, AssetId);
template MeshAsset ReadAssetFile<MeshAsset>(const PackFile&, AssetId);
template ModelAsset ReadAssetFile<ModelAsset>(const PackFile&, AssetId);
template EnvironmentAsset ReadAssetFile<EnvironmentAsset>(const PackFile&, AssetId);
template SkeletonAsset ReadAssetFile<SkeletonAsset>(const PackFile&, AssetId);
template ClipAsset ReadAssetFile<ClipAsset>(const PackFile&, AssetId);
template AnimationGraphAsset ReadAssetFile<AnimationGraphAsset>(const PackFile&, AssetId);
template BoneMaskAsset ReadAssetFile<BoneMaskAsset>(const PackFile&, AssetId);
template RagdollAsset ReadAssetFile<RagdollAsset>(const PackFile&, AssetId);
template SceneAsset ReadAssetFile<SceneAsset>(const PackFile&, AssetId);
template PrefabAsset ReadAssetFile<PrefabAsset>(const PackFile&, AssetId);
template AudioClipAsset ReadAssetFile<AudioClipAsset>(const PackFile&, AssetId);
template FontAsset ReadAssetFile<FontAsset>(const PackFile&, AssetId);
template CollisionMeshAsset ReadAssetFile<CollisionMeshAsset>(const PackFile&, AssetId);

}
