#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"

#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Compiled asset files: the form assets are stored in once the asset compiler has
// imported them, and loaded from at run time (see AssetManager.h).
//
// A compiled file holds exactly one asset, in a binary layout that loads with little more
// than copying: no text to parse, no images to decode, no mips to generate. Each file
// starts with a header,
//
//    magic "PKZA"     4 bytes
//    format version   uint32
//    asset type       uint8 (AssetType)
//    asset id         2 x uint64 (AssetId::High, AssetId::Low)
//
// followed by the asset's data, written field by field with BinaryWriter (see
// AssetFile.cpp for each type's layout). The header lets a loader reject a file that is
// not a compiled asset, was written by an incompatible version of the compiler, or is not
// the asset or type it asked for, rather than misreading it.
//
// Files are named by asset id, in a folder per first two hex digits of the id
// (GetCompiledAssetPath), so no folder ever holds more than a small fraction of a large
// project's files, and finding an asset's file needs no index.
//
// A packaged game keeps the same files in one pack instead (see Core/PackFile.h), each named
// by its asset id (GetPackedAssetName), and read from there unchanged: the pack is only
// where the bytes are, and the checks above are made either way.
//
// The format is the engine's own, and is not meant to be stable between engine versions:
// compiled files are a cache that can always be rebuilt from the sources. When the layout
// changes, s_AssetFileVersion (in AssetFile.cpp) is incremented, and the asset database
// recompiles everything (see AssetDatabase.h).
namespace Pikzel {

class PackFile;

inline constexpr std::string_view CompiledAssetExtension = ".pkasset";

// The version of the compiled asset format, written in every file's header.
uint32_t GetAssetFileVersion();

// Where the compiled file of the asset id lives under directory.
std::filesystem::path GetCompiledAssetPath(const std::filesystem::path& directory, AssetId id);

// The name of asset id's file in a pack of compiled assets: the id, in hex.
std::string GetPackedAssetName(AssetId id);

// The bytes of a compiled asset file holding asset, as asset id.
std::vector<std::byte> SerializeAsset(AssetId id, const TextureAsset& asset);
std::vector<std::byte> SerializeAsset(AssetId id, const MaterialAsset& asset);
std::vector<std::byte> SerializeAsset(AssetId id, const MeshAsset& asset);
std::vector<std::byte> SerializeAsset(AssetId id, const ModelAsset& asset);
std::vector<std::byte> SerializeAsset(AssetId id, const EnvironmentAsset& asset);
std::vector<std::byte> SerializeAsset(AssetId id, const SkeletonAsset& asset);
std::vector<std::byte> SerializeAsset(AssetId id, const ClipAsset& asset);
std::vector<std::byte> SerializeAsset(AssetId id, const AnimationGraphAsset& asset);
std::vector<std::byte> SerializeAsset(AssetId id, const BoneMaskAsset& asset);
std::vector<std::byte> SerializeAsset(AssetId id, const RagdollAsset& asset);
std::vector<std::byte> SerializeAsset(AssetId id, const SceneAsset& asset);
std::vector<std::byte> SerializeAsset(AssetId id, const PrefabAsset& asset);
std::vector<std::byte> SerializeAsset(AssetId id, const AudioClipAsset& asset);
std::vector<std::byte> SerializeAsset(AssetId id, const FontAsset& asset);
std::vector<std::byte> SerializeAsset(AssetId id, const CollisionMeshAsset& asset);

// Reads a compiled asset file's bytes back into an asset of type T. Throws
// std::runtime_error if the data is not a compiled asset file of the current version, is
// not of type T, is not the asset id, or is truncated or otherwise corrupt (an index out
// of range, an enumerator that does not exist).
template<typename T>
T DeserializeAsset(std::span<const std::byte> data, AssetId id);

// Writes asset to its compiled file under directory, creating folders as needed. The file
// is replaced in one step (Filesystem::WriteFile), so a reader never sees half of it.
template<typename T>
void WriteAssetFile(const std::filesystem::path& directory, AssetId id, const T& asset);

// Reads the compiled file of asset id from under directory. Throws std::runtime_error,
// naming the asset, if it cannot be read or fails DeserializeAsset's checks.
template<typename T>
T ReadAssetFile(const std::filesystem::path& directory, AssetId id);

// Reads asset id from a pack of compiled assets (see GetPackedAssetName). Throws
// std::runtime_error, naming the asset, if the pack does not hold it or it fails
// DeserializeAsset's checks.
template<typename T>
T ReadAssetFile(const PackFile& pack, AssetId id);

// Reads only the description of a compiled texture (its name, size, mip count, color space and
// format), leaving its texels empty: for tools that list textures, which would otherwise read
// every texture's mip chain to show a few numbers. Only the start of the file is read. Throws
// std::runtime_error, naming the texture, as ReadAssetFile does.
TextureAsset ReadTextureDescription(const std::filesystem::path& directory, AssetId id);

}
