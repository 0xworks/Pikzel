#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"

#include <optional>

namespace Pikzel {

class AssetDatabase;
class Scene;

// Building the small scenes the editor shows a single asset in: the asset browser's thumbnails
// (see AssetThumbnails) and the asset viewer (see AssetViewerPanel). Both draw the asset through
// a SceneRenderer of their own, so it looks exactly as it does in a scene; these put it in one.

// The illuminance of the preview's sun: a bright day's.
inline constexpr float PreviewSunIlluminance = 100'000.0f;

// The exposure a preview starts at: what a light meter chooses for the sun, opened half a stop.
// A preview is a product shot rather than a scene, there to show the asset clearly, and a
// metered exposure leaves dark-textured models (most characters' clothing) too dark to read,
// especially in a small thumbnail.
float GetPreviewEv100();

// Lights a preview: a sun shining down from the front left, an unshadowed fill light from the
// right so that the side the sun misses is not left to the sky alone, and a sky. With a panorama, the sky
// is the panorama, shown behind the asset, and there is no sun, since a panorama has its own
// light baked in. Without one, the simple sky lights the asset, shown behind it only if
// isBackgroundVisible.
void AddPreviewLighting(Scene& scene, std::optional<AssetId> panorama = std::nullopt, bool isBackgroundVisible = false);

// Whether PlaceAssetInScene can show assets of type.
bool CanPlaceInPreview(AssetType type);

// Puts the asset in scene, which should already be lit:
//  - a material on a sphere;
//  - a model whole;
//  - a mesh as its model places it, with every other mesh taken out, so that a skinned mesh has
//    its skeleton, without which it is not drawn at all; a mesh with no model, on its own;
//  - a skeleton with its model, for its pose to be drawn with SceneView::isSkeletonViewEnabled;
//  - an environment on a sphere (the sky itself is AddPreviewLighting's panorama).
// Skeletons are given their rest poses, as nothing plays on them. Reads what it needs from the
// database's compiled files. Throws std::runtime_error for a type it cannot show, or a file that
// cannot be read.
void PlaceAssetInScene(Scene& scene, const AssetDatabase& database, AssetId id, AssetType type);

}
