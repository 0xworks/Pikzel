#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scripting/ScriptFields.h"

#include <functional>
#include <span>
#include <string>
#include <string_view>

// What a project holds besides the file being worked on, which the file refers to: assets, by id,
// and script classes, by name.
//
// Files name assets by ids, which say nothing to a person and cannot be made up, so the tool also
// takes an asset by its reference: the source it is compiled from, relative to the Assets folder
// ("Models/Crate.glb"), with the asset's own name after a colon where the source holds several
// ("Models/Crate.glb:Lid"). The engine's own assets, which come from no source, have only a name
// ("Box").
namespace Pikzel {

struct FieldDescription;

struct ContentAsset {
   AssetId id;
   AssetType type = AssetType::Model;
   // The path of the source it was compiled from, relative to the Assets folder, with forward
   // slashes. Empty for the engine's own assets.
   std::string source;
   std::string name;
   // Whether it is its source's main asset, which the source's path alone refers to.
   bool isMain = false;
};

// Functions rather than data, so that a project's assets are only read, and .NET only started, by a
// command that needs them. Tests give their own.
struct ContentLookup {
   // Every compiled asset, and the engine's own.
   std::function<std::span<const ContentAsset>()> getAssets;
   // The script classes, or null if the project's scripts are not built, or it has none.
   std::function<const std::vector<ScriptClassDescription>*()> getScriptClasses;
   // As the prefab's file is now, rather than as it was last compiled.
   PrefabLookup findPrefab;
};

// How the asset can be named to ResolveAsset.
std::string GetAssetReference(const ContentAsset& asset);

const ContentAsset* FindContentAsset(const ContentLookup& lookup, AssetId id);

// The type of asset a component's field wants, as GetAssetTypeName names it, or empty for any. Most
// fields' descriptions say (FieldSettings::assetType). Those that the editor has its own way of
// choosing leave it out there, as it would give them a second, so they are known here.
std::string_view GetWantedAssetType(std::string_view component, const FieldDescription& field);

const ScriptClassDescription* FindScriptClass(const ContentLookup& lookup, std::string_view className);

// The asset text names, by id or by reference. type is the type of asset wanted, as
// GetAssetTypeName names it, or empty for any. A source's path refers to the source's asset of that
// type if it has just one, so that a mesh can be named by its model's file. Throws
// std::runtime_error if there is no such asset, it is of another type, or text could mean several.
const ContentAsset& ResolveAsset(const ContentLookup& lookup, std::string_view text, std::string_view type);

}
