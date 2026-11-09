#pragma once

#include "Pikzel/Asset/AssetId.h"

#include <array>

namespace Pikzel {

// The light surrounding the scene: everything visible in the distance (sky, ground, far-off
// surroundings), which lights every surface from every direction (image-based lighting) and
// is seen behind everything else.
//
// The environment is either an HDR panorama, an EnvironmentAsset, or, without one, a simple
// sky above the horizon and ground below it. Its brightness is set by Intensity, the
// luminance (candela per square metre) of a value of 1, so a panorama whose sky is about 1
// shows a sky of Intensity cd/m^2. Panoramas are rarely calibrated to real-world units, so
// that one number is how one is made to match the scene's lights. The default suits a scene
// lit by the sun: a clear sky is roughly 6,000 cd/m^2 against the sun's 100,000 lux.
//
// The entity's world rotation turns the environment, which is how a panorama's sun is lined
// up with the scene's sun. Its position and scale are ignored: an environment is infinitely
// far away, so it looks the same from everywhere.
//
// A scene has one environment. If several entities have this component, the renderer uses
// one of them, which one is unspecified; with none, it uses this component's defaults.
//
// Like MeshInstance, this is plain data, and the renderer prepares the environment from it
// when it is drawn (see SceneRenderer), so a scene stays independent of the GPU.
struct Environment {
   // Null for the simple sky.
   AssetId Panorama;
   // The simple sky's colors, as linear RGB, above and below the horizon. The ground is
   // darker, being lit by the sky and the sun rather than shining itself.
   std::array<float, 3> SkyColor = {0.7f, 0.85f, 1.0f};
   std::array<float, 3> GroundColor = {0.33f, 0.3f, 0.27f};
   float Intensity = 6000.0f;
   // Whether the environment is seen behind the scene, rather than black. It lights the
   // scene either way, so a model can be lit by a panorama while shown against a plain
   // background.
   bool IsBackgroundVisible = true;
};

}
