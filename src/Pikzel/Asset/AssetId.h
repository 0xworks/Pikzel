#pragma once

#include "Pikzel/Core/Guid.h"

namespace Pikzel {

// The stable identity of an asset: a Guid that never changes for the asset's lifetime,
// however its source file is renamed or moved. Scenes, materials and anything else that
// refers to an asset store its AssetId, never a path.
//
// A source file's id is random (GenerateGuid), created when the file is first seen and kept
// in the .meta file next to it (see AssetDatabase.h). The assets imported from it (the
// meshes, materials and textures of a glTF file, say) get ids derived from the source's id
// and the sub-asset's name (DeriveGuid), so they need not be stored anywhere and come out
// the same every time the source is imported.
//
// An alias rather than a type of its own, so that Core, and field reflection with it, need
// not know about assets: a field holding an AssetId is a Guid field with FieldHint::Asset.
// The cost is that the compiler cannot tell an AssetId from any other Guid.
using AssetId = Guid;

}
