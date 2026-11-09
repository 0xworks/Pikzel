#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Core/BinaryStream.h"
#include "Pikzel/Core/Filesystem.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <array>
#include <bit>
#include <format>
#include <stdexcept>
#include <string>

namespace Pikzel {

namespace {

// Increment whenever the layout of any asset type changes.
constexpr uint32_t s_AssetFileVersion = 1;

constexpr std::array<char, 4> s_Magic = {'P', 'K', 'Z', 'A'};

// The fewest bytes a node or submesh can occupy, for checking counts before allocating.
constexpr std::size_t s_MinNodeSize = 4;
constexpr std::size_t s_MinSubmeshSize = 16;


// --- Writing ---

void WriteHeader(BinaryWriter& writer, const AssetType type, const AssetId id) {
   writer.Write(s_Magic);
   writer.Write(s_AssetFileVersion);
   writer.Write(type);
   writer.Write(id.High);
   writer.Write(id.Low);
}


void WriteId(BinaryWriter& writer, const AssetId id) {
   writer.Write(id.High);
   writer.Write(id.Low);
}


// A flag byte, then the value if there is one.
void WriteOptionalId(BinaryWriter& writer, const std::optional<AssetId>& id) {
   writer.Write(static_cast<uint8_t>(id.has_value()));
   if (id) {
      WriteId(writer, *id);
   }
}


void WriteOptionalIndex(BinaryWriter& writer, const std::optional<uint32_t>& index) {
   writer.Write(static_cast<uint8_t>(index.has_value()));
   if (index) {
      writer.Write(*index);
   }
}


void WriteVector3(BinaryWriter& writer, const rtm::vector4f& vector) {
   writer.Write(std::array<float, 3>{rtm::vector_get_x(vector), rtm::vector_get_y(vector), rtm::vector_get_z(vector)});
}


void WriteBounds(BinaryWriter& writer, const BoundingBox& bounds) {
   WriteVector3(writer, bounds.min);
   WriteVector3(writer, bounds.max);
}


void WriteTransform(BinaryWriter& writer, const rtm::vqvf& transform) {
   const rtm::quatf rotation = transform.rotation;
   writer.Write(std::array<float, 4>{rtm::quat_get_x(rotation), rtm::quat_get_y(rotation), rtm::quat_get_z(rotation), rtm::quat_get_w(rotation)});
   WriteVector3(writer, transform.translation);
   WriteVector3(writer, transform.scale);
}


void WriteLight(BinaryWriter& writer, const LightData& light) {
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
Enum ReadEnum(BinaryReader& reader, const Enum last, const std::string_view what) {
   const auto value = reader.Read<std::underlying_type_t<Enum>>();
   if (value > static_cast<std::underlying_type_t<Enum>>(last)) {
      throw std::runtime_error(std::format("{} has the unknown value {}", what, value));
   }
   return static_cast<Enum>(value);
}


bool ReadFlag(BinaryReader& reader) {
   const auto flag = reader.Read<uint8_t>();
   if (flag > 1) {
      throw std::runtime_error(std::format("Corrupt data: a flag byte of {}", flag));
   }
   return flag == 1;
}


AssetId ReadId(BinaryReader& reader) {
   AssetId id;
   id.High = reader.Read<uint64_t>();
   id.Low = reader.Read<uint64_t>();
   return id;
}


std::optional<AssetId> ReadOptionalId(BinaryReader& reader) {
   if (!ReadFlag(reader)) {
      return std::nullopt;
   }
   return ReadId(reader);
}


std::optional<uint32_t> ReadOptionalIndex(BinaryReader& reader) {
   if (!ReadFlag(reader)) {
      return std::nullopt;
   }
   return reader.Read<uint32_t>();
}


rtm::vector4f ReadVector3(BinaryReader& reader) {
   const auto values = reader.Read<std::array<float, 3>>();
   return rtm::vector_set(values[0], values[1], values[2], 0.0f);
}


BoundingBox ReadBounds(BinaryReader& reader) {
   BoundingBox bounds;
   bounds.min = ReadVector3(reader);
   bounds.max = ReadVector3(reader);
   return bounds;
}


rtm::vqvf ReadTransform(BinaryReader& reader) {
   const auto rotation = reader.Read<std::array<float, 4>>();
   const rtm::vector4f translation = ReadVector3(reader);
   const rtm::vector4f scale = ReadVector3(reader);
   return rtm::vqv_set(rtm::quat_set(rotation[0], rotation[1], rotation[2], rotation[3]), translation, scale);
}


LightData ReadLight(BinaryReader& reader) {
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
void ReadHeader(BinaryReader& reader, const AssetType expectedType, const AssetId expectedId) {
   if (reader.Read<std::array<char, 4>>() != s_Magic) {
      throw std::runtime_error("Not a compiled asset file");
   }
   const auto version = reader.Read<uint32_t>();
   if (version != s_AssetFileVersion) {
      throw std::runtime_error(std::format("The file is compiled asset format version {}, but this engine reads version {}", version, s_AssetFileVersion));
   }
   const AssetType type = ReadEnum(reader, AssetType::Environment, "The asset type");
   if (type != expectedType) {
      throw std::runtime_error(std::format("The file holds a {}, not a {}", GetAssetTypeName(type), GetAssetTypeName(expectedType)));
   }
   const AssetId id = ReadId(reader);
   if (id != expectedId) {
      throw std::runtime_error(std::format("The file holds asset {}, not {}", id, expectedId));
   }
}


void CheckIndex(const uint32_t index, const std::size_t count, const std::string_view what) {
   if (index >= count) {
      throw std::runtime_error(std::format("Corrupt data: {} {} is out of range (there are {})", what, index, count));
   }
}


// The total size, in bytes, of an RGBA8 image's mip chain.
std::size_t GetMipChainSize(const uint32_t width, const uint32_t height, const uint32_t mipCount) {
   std::size_t size = 0;
   for (uint32_t mip = 0; mip < mipCount; ++mip) {
      size += std::size_t{std::max(width >> mip, 1u)} * std::max(height >> mip, 1u) * 4;
   }
   return size;
}


// --- Each asset type's data ---

void WriteData(BinaryWriter& writer, const TextureAsset& texture) {
   writer.WriteString(texture.name);
   writer.Write(texture.width);
   writer.Write(texture.height);
   writer.Write(texture.mipCount);
   writer.Write(texture.colorSpace);
   writer.WriteVector(texture.texels);
}


void ReadData(BinaryReader& reader, TextureAsset& texture) {
   texture.name = reader.ReadString();
   texture.width = reader.Read<uint32_t>();
   texture.height = reader.Read<uint32_t>();
   texture.mipCount = reader.Read<uint32_t>();
   texture.colorSpace = ReadEnum(reader, ColorSpace::Srgb, "A texture's color space");
   if (texture.width == 0 || texture.height == 0 || texture.mipCount == 0 || texture.mipCount > static_cast<uint32_t>(std::bit_width(std::max(texture.width, texture.height)))) {
      throw std::runtime_error(std::format("Corrupt data: a {}x{} texture with {} mip levels", texture.width, texture.height, texture.mipCount));
   }
   texture.texels = reader.ReadVector<std::byte>();
   if (texture.texels.size() != GetMipChainSize(texture.width, texture.height, texture.mipCount)) {
      throw std::runtime_error(std::format("Corrupt data: {} bytes of texels for a {}x{} texture with {} mip levels", texture.texels.size(), texture.width, texture.height, texture.mipCount));
   }
}


void WriteData(BinaryWriter& writer, const MaterialAsset& material) {
   writer.WriteString(material.name);
   writer.Write(material.baseColorFactor);
   WriteOptionalId(writer, material.baseColorTexture);
   writer.Write(material.metallicFactor);
   writer.Write(material.roughnessFactor);
   WriteOptionalId(writer, material.metallicRoughnessTexture);
   WriteOptionalId(writer, material.normalTexture);
   writer.Write(material.normalScale);
   WriteOptionalId(writer, material.occlusionTexture);
   writer.Write(material.occlusionStrength);
   writer.Write(material.emissiveFactor);
   WriteOptionalId(writer, material.emissiveTexture);
   writer.Write(material.alphaMode);
   writer.Write(material.alphaCutoff);
   writer.Write(static_cast<uint8_t>(material.isDoubleSided));
}


void ReadData(BinaryReader& reader, MaterialAsset& material) {
   material.name = reader.ReadString();
   material.baseColorFactor = reader.Read<std::array<float, 4>>();
   material.baseColorTexture = ReadOptionalId(reader);
   material.metallicFactor = reader.Read<float>();
   material.roughnessFactor = reader.Read<float>();
   material.metallicRoughnessTexture = ReadOptionalId(reader);
   material.normalTexture = ReadOptionalId(reader);
   material.normalScale = reader.Read<float>();
   material.occlusionTexture = ReadOptionalId(reader);
   material.occlusionStrength = reader.Read<float>();
   material.emissiveFactor = reader.Read<std::array<float, 3>>();
   material.emissiveTexture = ReadOptionalId(reader);
   material.alphaMode = ReadEnum(reader, AlphaMode::Blend, "A material's alpha mode");
   material.alphaCutoff = reader.Read<float>();
   material.isDoubleSided = ReadFlag(reader);
}


void WriteData(BinaryWriter& writer, const MeshAsset& mesh) {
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
   }
   WriteBounds(writer, mesh.bounds);
}


void ReadData(BinaryReader& reader, MeshAsset& mesh) {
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

      // A renderer draws these ranges straight from GPU buffers, where reading out of
      // range is undefined behaviour, so they are checked here, once, at load.
      if (std::size_t{submesh.firstIndex} + submesh.indexCount > mesh.indices.size() || std::size_t{submesh.baseVertex} + submesh.vertexCount > mesh.vertices.size()) {
         throw std::runtime_error("Corrupt data: a submesh's range is outside the mesh's indices or vertices");
      }
      for (uint32_t i = submesh.firstIndex; i < submesh.firstIndex + submesh.indexCount; ++i) {
         CheckIndex(mesh.indices[i], submesh.vertexCount, "vertex index");
      }
   }
   mesh.bounds = ReadBounds(reader);
}


void WriteData(BinaryWriter& writer, const ModelAsset& model) {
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
      WriteOptionalIndex(writer, node.parent);
      writer.WriteVector(node.children);
   }
   writer.WriteVector(model.rootNodes);
}


void ReadData(BinaryReader& reader, ModelAsset& model) {
   model.name = reader.ReadString();
   model.nodes.resize(reader.ReadCount(s_MinNodeSize));
   for (ModelNode& node : model.nodes) {
      node.name = reader.ReadString();
      node.localTransform = ReadTransform(reader);
      node.mesh = ReadOptionalId(reader);
      if (ReadFlag(reader)) {
         node.light = ReadLight(reader);
      }
      node.parent = ReadOptionalIndex(reader);
      node.children = reader.ReadVector<uint32_t>();
   }
   model.rootNodes = reader.ReadVector<uint32_t>();

   for (const ModelNode& node : model.nodes) {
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
// without an upper limit, which 8-bit formats cannot hold. Half floats (or BC6H, through KTX)
// would halve the file, and are where this should go once files get large; for now the
// importer keeps panoramas small instead (see AssetDatabase.cpp).
void WriteData(BinaryWriter& writer, const EnvironmentAsset& environment) {
   writer.WriteString(environment.name);
   writer.Write(environment.panorama.width);
   writer.Write(environment.panorama.height);
   writer.WriteVector(environment.panorama.texels);
}


void ReadData(BinaryReader& reader, EnvironmentAsset& environment) {
   environment.name = reader.ReadString();
   HdrImageData& panorama = environment.panorama;
   panorama.width = reader.Read<uint32_t>();
   panorama.height = reader.Read<uint32_t>();
   panorama.texels = reader.ReadVector<float>();
   if (panorama.width == 0 || panorama.height == 0 || panorama.texels.size() != std::size_t{panorama.width} * panorama.height * 4) {
      throw std::runtime_error(std::format("Corrupt data: {} texel values for a {}x{} panorama", panorama.texels.size(), panorama.width, panorama.height));
   }
}


template<typename T>
std::vector<std::byte> Serialize(const AssetId id, const T& asset) {
   BinaryWriter writer;
   WriteHeader(writer, AssetTraits<T>::Type, id);
   WriteData(writer, asset);
   return writer.TakeData();
}

}


uint32_t GetAssetFileVersion() {
   return s_AssetFileVersion;
}


std::filesystem::path GetCompiledAssetPath(const std::filesystem::path& directory, const AssetId id) {
   const std::string name = std::format("{}", id);
   return directory / name.substr(0, 2) / (name + std::string(CompiledAssetExtension));
}


std::vector<std::byte> SerializeAsset(const AssetId id, const TextureAsset& asset) {
   return Serialize(id, asset);
}


std::vector<std::byte> SerializeAsset(const AssetId id, const MaterialAsset& asset) {
   return Serialize(id, asset);
}


std::vector<std::byte> SerializeAsset(const AssetId id, const MeshAsset& asset) {
   return Serialize(id, asset);
}


std::vector<std::byte> SerializeAsset(const AssetId id, const ModelAsset& asset) {
   return Serialize(id, asset);
}


std::vector<std::byte> SerializeAsset(const AssetId id, const EnvironmentAsset& asset) {
   return Serialize(id, asset);
}


template<typename T>
T DeserializeAsset(const std::span<const std::byte> data, const AssetId id) {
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
void WriteAssetFile(const std::filesystem::path& directory, const AssetId id, const T& asset) {
   const std::filesystem::path path = GetCompiledAssetPath(directory, id);
   std::filesystem::create_directories(path.parent_path());
   Filesystem::WriteFile(path, SerializeAsset(id, asset));
}


template<typename T>
T ReadAssetFile(const std::filesystem::path& directory, const AssetId id) {
   const std::filesystem::path path = GetCompiledAssetPath(directory, id);
   try {
      return DeserializeAsset<T>(Filesystem::ReadBinaryFile(path), id);
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to load {} {}: {}", GetAssetTypeName(AssetTraits<T>::Type), id, e.what()));
   }
}


// The templates are defined here, so they are instantiated here for every asset type.
template TextureAsset DeserializeAsset<TextureAsset>(std::span<const std::byte>, AssetId);
template MaterialAsset DeserializeAsset<MaterialAsset>(std::span<const std::byte>, AssetId);
template MeshAsset DeserializeAsset<MeshAsset>(std::span<const std::byte>, AssetId);
template ModelAsset DeserializeAsset<ModelAsset>(std::span<const std::byte>, AssetId);
template EnvironmentAsset DeserializeAsset<EnvironmentAsset>(std::span<const std::byte>, AssetId);

template void WriteAssetFile<TextureAsset>(const std::filesystem::path&, AssetId, const TextureAsset&);
template void WriteAssetFile<MaterialAsset>(const std::filesystem::path&, AssetId, const MaterialAsset&);
template void WriteAssetFile<MeshAsset>(const std::filesystem::path&, AssetId, const MeshAsset&);
template void WriteAssetFile<ModelAsset>(const std::filesystem::path&, AssetId, const ModelAsset&);
template void WriteAssetFile<EnvironmentAsset>(const std::filesystem::path&, AssetId, const EnvironmentAsset&);

template TextureAsset ReadAssetFile<TextureAsset>(const std::filesystem::path&, AssetId);
template MaterialAsset ReadAssetFile<MaterialAsset>(const std::filesystem::path&, AssetId);
template MeshAsset ReadAssetFile<MeshAsset>(const std::filesystem::path&, AssetId);
template ModelAsset ReadAssetFile<ModelAsset>(const std::filesystem::path&, AssetId);
template EnvironmentAsset ReadAssetFile<EnvironmentAsset>(const std::filesystem::path&, AssetId);

}
