#include "PikzelContent/ContentLookup.h"
#include "Pikzel/Core/Guid.h"
#include "Pikzel/Core/Reflection.h"

#include <algorithm>
#include <array>
#include <format>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <vector>

namespace Pikzel {

std::string
GetAssetReference(const ContentAsset& asset) {
   if (asset.source.empty()) {
      return asset.name;
   }
   return asset.isMain ? asset.source : std::format("{}:{}", asset.source, asset.name);
}


const ContentAsset*
FindContentAsset(const ContentLookup& lookup, const AssetId id) {
   const std::span<const ContentAsset> assets = lookup.getAssets();
   const auto found = std::ranges::find(assets, id, &ContentAsset::id);
   return found != assets.end() ? &*found : nullptr;
}


std::string_view
GetWantedAssetType(const std::string_view component, const FieldDescription& field) {
   if (!field.settings.assetType.empty()) {
      return field.settings.assetType;
   }
   struct Wanted {
      std::string_view component;
      std::string_view field;
      AssetType type;
   };
   static constexpr std::array wanted = {
      Wanted{"MeshInstance", "mesh", AssetType::Mesh},
      Wanted{"SkeletonPose", "skeleton", AssetType::Skeleton},
      Wanted{"Animator", "graph", AssetType::AnimationGraph},
      Wanted{"Animator", "clip", AssetType::Clip},
      Wanted{"Animator", "clipInputs", AssetType::Clip},
      Wanted{"SkyLight", "panorama", AssetType::Environment},
   };
   const auto found = std::ranges::find_if(wanted, [&](const Wanted& entry) {
      return entry.component == component && entry.field == field.name;
   });
   return found != wanted.end() ? GetAssetTypeName(found->type) : std::string_view();
}


const ScriptClassDescription*
FindScriptClass(const ContentLookup& lookup, const std::string_view className) {
   const std::vector<ScriptClassDescription>* classes = lookup.getScriptClasses();
   if (classes == nullptr) {
      return nullptr;
   }
   const auto found = std::ranges::find(*classes, className, &ScriptClassDescription::name);
   return found != classes->end() ? &*found : nullptr;
}


const ContentAsset&
ResolveAsset(const ContentLookup& lookup, const std::string_view text, const std::string_view type) {
   const auto isWanted = [&](const ContentAsset& asset) {
      return type.empty() || GetAssetTypeName(asset.type) == type;
   };

   std::vector<const ContentAsset*> named;
   if (const std::optional<Guid> id = ParseGuid(text)) {
      if (const ContentAsset* asset = FindContentAsset(lookup, *id)) {
         named.push_back(asset);
      }
   } else {
      // Separators either way round, as a path may be typed or completed by a shell.
      std::string reference(text);
      std::ranges::replace(reference, '\\', '/');
      for (const ContentAsset& asset : lookup.getAssets()) {
         if (GetAssetReference(asset) == reference || (!asset.source.empty() && asset.source == reference) || (!asset.source.empty() && reference == std::format("{}:{}", asset.source, asset.name))) {
            named.push_back(&asset);
         }
      }
   }
   if (named.empty()) {
      throw std::runtime_error(std::format("the project has no compiled asset '{}' (the assets command lists them, and --build compiles any that are new or changed)", text));
   }

   std::vector<const ContentAsset*> wanted;
   std::ranges::copy_if(named, std::back_inserter(wanted), [&](const ContentAsset* asset) {
      return isWanted(*asset);
   });
   if (wanted.empty()) {
      throw std::runtime_error(std::format("'{}' is a {}, not a {}", text, GetAssetTypeName(named.front()->type), type));
   }
   if (wanted.size() == 1) {
      return *wanted.front();
   }
   // With no type to choose by, a source's path means its main asset.
   if (type.empty()) {
      const auto main = std::ranges::find_if(wanted, &ContentAsset::isMain);
      if (main != wanted.end()) {
         return **main;
      }
   }
   std::string choices;
   for (const ContentAsset* asset : wanted) {
      choices += std::format("\n   {}  {}", asset->id, GetAssetReference(*asset));
   }
   throw std::runtime_error(std::format("'{}' could be any of:{}", text, choices));
}

}
