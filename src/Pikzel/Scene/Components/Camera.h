#pragma once

#include "Pikzel/Scene/Entity.h"

#include <cstdint>
#include <numbers>

namespace Pikzel {

class Scene;

// A viewpoint the game is seen from, placed by the entity's world transform. Like every camera
// in the engine (see Renderer/Camera.h), it looks down its local -Z axis, with +Y up and +X to
// its right.
//
// Because the camera is an entity, everything that places entities places cameras: a camera
// can be a child of a character, attached to a joint with a Socket (a head camera), or moved
// by a script. The component holds only how the camera sees; where it is comes from the
// hierarchy. Scale in the world transform is ignored: a camera's axes are normalised before
// they are used.
//
// A scene may have several cameras. The one a scene starts with is its primary camera (see
// FindPrimaryCamera); the game switches to others at runtime through the CameraSystem, which
// keeps the cameras it has been asked to show apart from the scene's data.
//
// Only perspective projection is supported. The renderer is built around it (shadow cascades
// are fitted to a perspective frustum, and the grid and picking use one), so an orthographic
// camera waits until a game needs one.
//
// Plain data: SceneView (Renderer/SceneView.h) turns a camera into what the renderer draws
// with, so a scene stays independent of the renderer.
struct Camera {
   // The full vertical field of view, in radians. The horizontal field of view follows from
   // the aspect ratio of whatever the camera is rendered into.
   float VerticalFov = std::numbers::pi_v<float> / 3.0f;
   // The distance to the near clipping plane. There is no far plane: the renderer's reversed-Z
   // projection has it at infinity.
   float NearDistance = 0.1f;
   // The camera's exposure value at ISO 100 (see Renderer/Exposure.h). The default suits a
   // scene lit by the sun. With automatic exposure, only until the first measurement.
   float Ev100 = 15.0f;
   // Whether the camera chooses its exposure by measuring what it sees, and adapts as that
   // changes, as the eye does (see Renderer/AutoExposure.h).
   bool IsAutoExposureEnabled = false;
   // For automatic exposure: stops added to the measured exposure (positive brightens), and the
   // range of EV100 it stays within (see AutoExposureSettings).
   float ExposureCompensation = 0.0f;
   float MinEv100 = -2.0f;
   float MaxEv100 = 18.0f;
   // How much of the image is spread into a glow around bright light, as a lens scatters it, from
   // 0 (no bloom) to 1 (see SceneView::bloomStrength). The default is subtle, as a clean lens is;
   // about 0.15 to 0.3 gives a stylised glow, without the emissive surfaces having to be made so
   // bright that the tone mapper turns them white.
   float BloomStrength = 0.04f;
   // Whether this is the camera the scene is seen from when nothing else has been asked for
   // (see CameraSystem).
   bool IsPrimary = false;
};

// The scene's primary camera: the camera marked IsPrimary, or, if none is, the scene's only
// camera. When several are marked, or none is and there are several cameras, the one with the
// lowest entity handle is chosen, so that the choice does not change from frame to frame, and
// tools should warn about it (see CountPrimaryCameras). Null if the scene has no camera.
Entity FindPrimaryCamera(const Scene& scene);

// How many of the scene's cameras are marked IsPrimary. Anything but one, in a scene with
// several cameras, leaves the primary camera to the tiebreak.
uint32_t CountPrimaryCameras(const Scene& scene);

}
