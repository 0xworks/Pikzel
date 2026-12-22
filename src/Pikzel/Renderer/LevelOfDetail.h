#pragma once

#include "Pikzel/Asset/AssetTypes.h"

#include <cstdint>
#include <span>

// Choosing which of a submesh's levels of detail to draw (see AddLevelsOfDetail in
// PikzelAssetPipeline/MeshOptimization.h, which makes them). Nothing here touches the GPU.
//
// Each level says how far its surface may be from the full one's. The renderer turns the largest
// error that will not be noticed into a distance in the world, and draws the simplest level within
// it:
//
//  - Seen by the camera, the error may cover a pixel or so. A pixel covers more of the world the
//    further away it is, in proportion, so distant objects are drawn with simpler levels. The same
//    rule accounts for the image's size and the field of view.
//  - In a cascade of the directional light's shadow map, the error may cover part of a texel. The
//    projection is orthographic, so a texel covers as much everywhere in the map, and a whole
//    cascade allows one error. The camera's distance does not matter in itself: the far cascades,
//    into which nearly everything is drawn, have the largest texels, so the simplest levels.
//
// The level is chosen afresh each frame, and changes from one frame to the next with no fade. The
// change is as small on screen as the error, which is what keeps it from being noticed.
namespace Pikzel {

// How much of the world a pixel covers, at a distance of 1, in a perspective view height pixels high.
float GetPixelSize(float verticalFov, uint32_t height);

// The simplest of lods, which are in order of error, with an error of at most maxError, or null if
// none is that exact and the submesh itself must be drawn.
const MeshLod* SelectLod(std::span<const MeshLod> lods, float maxError);

}
