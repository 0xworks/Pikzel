#pragma once

#include "Pikzel/Asset/AssetDatabase.h"
#include "Pikzel/Asset/AssetId.h"

#include <vector>

// References from a scene's components to assets: a mesh instance's mesh and materials, an
// Animator's graph and clips, a Ragdoll's ragdoll.
//
// A component holds such a reference as the asset's id, in a field with FieldHint::Asset (a
// Guid, or a GuidMap of them), just as it holds a reference to an entity in a field with
// FieldHint::Entity (see EntityReferences.h). The hint is what lets code that knows no component
// types find every asset a scene uses: the asset compiler, listing a scene's dependencies when it
// compiles one (see SceneDependencyReader in Asset/AssetDatabase.h), and anything else that wants
// to know what a scene needs without loading it.
//
// A component that holds asset ids where its fields cannot describe them names a visitor of its
// own (ComponentDescription::visitAssetReferences), as one does for entities: a Script, whose
// Prefab fields are inside its JSON object of field values.
namespace Pikzel {

class ComponentRegistry;
class Scene;

// Every asset the scene's registered components refer to: each non-null Guid field with
// FieldHint::Asset, each Guid of a GuidMap field with it, those in the elements of List fields,
// and those components' visitors find. Sorted, without duplicates.
std::vector<AssetId> ListAssetReferences(const Scene& scene, const ComponentRegistry& registry);

// A SceneDependencyReader for the asset database: reads a scene file's text with registry
// (DeserializeScene), which also checks it, and lists the assets it refers to. registry is held by
// reference, so it must outlive the database it is given to. It is only read, so the reader can be
// called from several threads at once, as a database's imports call it.
SceneDependencyReader MakeSceneDependencyReader(const ComponentRegistry& registry);

}
