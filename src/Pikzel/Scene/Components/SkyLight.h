#pragma once

#include "Pikzel/Asset/AssetId.h"

#include <array>
#include <cstdint>

namespace Pikzel {

// What the sky is when a SkyLight has no panorama.
enum class SkyType : uint8_t {
   // The sky color above the horizon, blending into the ground color below it.
   Gradient,
   // A physically based atmosphere, lit by the scene's sun: light from the brightest
   // directional light scattered by air and haze (see docs/Lighting.md).
   Atmosphere,
};

// Light from the distant surroundings: the sky, the ground and anything far enough away to be
// treated as infinitely distant. It lights every surface from every direction (image-based
// lighting), and is also shown behind everything else as the scene's background.
//
// The surroundings are either an HDR panorama, an EnvironmentAsset, or, without one, a sky made
// by the renderer (see SkyType): a simple gradient, or an atmosphere. The atmosphere's
// brightness comes from its sun; the others' is set by Intensity, the
// luminance (candela per square metre) of a value of 1, so a panorama whose sky is about 1
// shows a sky of Intensity cd/m^2. Panoramas are rarely calibrated to real-world units, so
// that one number is how one is made to match the scene's lights. The default suits a scene
// lit by the sun: a clear sky is roughly 6,000 cd/m^2 against the sun's 100,000 lux.
//
// The entity's world rotation turns the surroundings, which is how a panorama's sun is lined
// up with the scene's sun. Its position and scale are ignored: the surroundings are infinitely
// far away, so they look the same from everywhere. The atmosphere ignores the rotation too: it
// is the same all around the vertical, and its sun is the scene's.
//
// A scene has one sky light. If several entities have this component, the renderer uses one
// of them, which one is unspecified; with none, it uses this component's defaults.
//
// The name is Unreal's, for the same idea, and says what the component is: a light, placed in
// the scene like the others, whose source is the sky. It was called Environment, which was
// vague and, in C#, clashed with System.Environment. EnvironmentLight was considered, but the
// "environment" it would light from is the panorama asset (EnvironmentAsset), not the
// component. WorldEnvironment (Godot's, roughly) was rejected because it invites the
// component to grow into a bag of scene-wide render settings (fog, exposure, tone mapping),
// which belong elsewhere.
//
// Like MeshInstance, this is plain data, and the renderer prepares the environment maps from
// it when it is drawn (see SceneRenderer), so a scene stays independent of the GPU.
struct SkyLight {
   // Null for a sky made by the renderer, of the type below.
   AssetId Panorama;
   SkyType Type = SkyType::Gradient;
   // The gradient's colors, as linear RGB, above and below the horizon. The ground is
   // darker, being lit by the sky and the sun rather than shining itself. For the
   // atmosphere, the ground color is the ground's albedo: the fraction of light it reflects.
   std::array<float, 3> SkyColor = {0.7f, 0.85f, 1.0f};
   std::array<float, 3> GroundColor = {0.33f, 0.3f, 0.27f};
   float Intensity = 6000.0f;
   // Whether the surroundings are seen behind the scene, rather than black. They light the
   // scene either way, so a model can be lit by a panorama while shown against a plain
   // background.
   bool IsBackgroundVisible = true;
   // The atmosphere's air molecules and haze (aerosols: dust, water droplets, pollution), as
   // multiples of Earth's on a clear day. Air scatters blue light more than red, which makes
   // the sky blue and sunsets red; haze scatters all colors alike, mostly forwards, which
   // whitens the sky and makes a bright glow around the sun.
   float AirDensity = 1.0f;
   float Haze = 1.0f;
};

}
