#include "PikzelAssetPipeline/SceneDependencies.h"
#include "Pikzel/Scene/AssetReferences.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/SceneSerializer.h"

#include <string_view>

namespace Pikzel {

SceneDependencyReader
MakeSceneDependencyReader(const ComponentRegistry& registry) {
   return [&registry](const std::string_view sceneText) {
      // A scene file's paths are relative to the file, but an asset's dependencies are ids, so
      // where the paths would resolve to does not matter here.
      return ListAssetReferences(DeserializeScene(sceneText, registry, {}), registry);
   };
}

}
