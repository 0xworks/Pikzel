#pragma once

#include "PikzelAssetPipeline/AssetDatabase.h"

namespace Pikzel {

class ComponentRegistry;

// A SceneDependencyReader for the asset database: reads a scene file's text with registry
// (DeserializeScene), which also checks it, and lists the assets it refers to (see
// Scene/AssetReferences.h). registry is held by reference, so it must outlive the database it is
// given to. It is only read, so the reader can be called from several threads at once, as a
// database's imports call it.
SceneDependencyReader MakeSceneDependencyReader(const ComponentRegistry& registry);

}
