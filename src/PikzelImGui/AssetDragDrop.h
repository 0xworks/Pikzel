#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"

#include <optional>
#include <span>

// Dragging assets from a tool's asset list (the editor's asset browser) onto whatever takes
// them: a scene, a component's field, a graph node's property.
namespace Pikzel {

class AssetDatabase;

// The type of an asset being dragged. The payload is its AssetId.
inline constexpr const char* AssetPayloadType = "PKZL_ASSET";

// Call between BeginDragDropTarget and EndDragDropTarget. Returns the id of an asset dropped on
// the target, once the mouse is released: one of the given type, or of any type if type is
// empty. Others, and assets the database does not know, are not accepted.
std::optional<AssetId> AcceptAssetDrop(const AssetDatabase& database, std::optional<AssetType> type);

// As above, for a target that takes assets of any of several types, such as a scene, which takes
// models and prefabs. The caller finds out which from the database.
std::optional<AssetId> AcceptAssetDrop(const AssetDatabase& database, std::span<const AssetType> types);

}
