// ModelViewer: imports a glTF or FBX model and draws it, with a camera that orbits it.
//
//    ModelViewer <model.gltf | model.glb | model.fbx> [--environment <panorama.hdr>] [--ev100 <exposure value>] [--clip <name>] [--speed <factor>] [--root-motion <joint>] [--event <name>@<seconds>] [--show-cascades] [--show-light-clusters] [--show-skeleton] [--d3d12]
//
// Left drag orbits, right or middle drag pans, and the mouse wheel zooms.
//
// The example shows the path from a source asset to the screen:
//
//  - the model is imported on the CPU into the engine's own representation (ModelData,
//    see PikzelAssetPipeline/GltfImporter.h and PikzelAssetPipeline/FbxImporter.h), which knows nothing about the GPU;
//  - it is split into assets (SplitModel, see PikzelAssetPipeline/ModelSplitter.h): a model asset for
//    its node hierarchy, and mesh, material, texture, skeleton and clip assets, which refer to
//    each other by asset id. These go straight to an AssetManager (AssetManager::Add). A game would
//    instead load assets compiled ahead of time by the asset compiler, and the editor
//    compiles a project's sources itself (see PikzelAssetPipeline/AssetDatabase.h); this example skips
//    that step, so it can show any glTF or FBX file without a project;
//  - the model's node hierarchy becomes entities in a Scene (InstantiateModel): each node
//    an entity with a Transform, the nodes with meshes holding a MeshInstance that names
//    the mesh by asset id, and the nodes with lights a Light. A skeleton's joints become
//    no entities: the skeleton is posed in a SkeletonPose, on the entity it hangs from;
//  - each frame, the animation system (Scene/AnimationSystem.h) plays each Animator's clip
//    and poses its skeleton, and the renderer skins the meshes bound to it;
//  - the scene renderer finds each mesh in the asset manager, and uploads it with its
//    materials and textures (SceneRenderer::LoadAssets does it at once, before the first
//    frame);
//  - each frame, the scene renderer draws whatever the scene holds (see
//    Renderer/SceneRenderer.h for what it does: PBR shading, image-based lighting, cascaded
//    shadows for the sun and shadow maps for spot and point lights);
//  - the example decides what the renderer should not: where the camera is, how to expose
//    the image, what the environment looks like, and whether to add a sun to a model that
//    has no lights of its own. The environment is an entity with a SkyLight component,
//    whose panorama, given with --environment, is added to the asset manager like the
//    model's assets, or else a simple sky.
//
// An animated model plays its first animation, looping. --clip chooses another by name (the
// log lists them), and --speed plays it faster, slower or (negative) backwards.
//
// --root-motion takes root motion out of the clips from the joint named (see
// Animation/RootMotion.h), and the character then walks away across the scene as its clip
// moves it, rather than snapping back each loop: the camera stays put, so pan to follow it.
// --event adds an event to the clip (to every clip without --clip), such as
// --event FootDown@0.4, and the log reports each one as it is passed. In a project, both are
// import settings in the model's .meta file (see docs/AssetSystem.md).
//
// --show-cascades tints each shadow cascade a different colour, and --show-light-clusters shows how
// many lights light each part of the image. See docs/SceneRenderer.md and docs/Lighting.md.
// --show-skeleton draws every skeleton's bones and joint axes over the
// model (see docs/Animation.md).
//
// Sample models are not included in the repository. The Khronos glTF sample assets
// (https://github.com/KhronosGroup/glTF-Sample-Assets) are a good source; DamagedHelmet
// and Sponza are a useful pair, one a single detailed object and the other a scene.
//
// It runs on Vulkan by default. Pass --d3d12 to run on D3D12 instead (only available when
// the engine is built with PKZL_ENABLE_D3D12).

#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/Image.h"
#include "Pikzel/Asset/ModelData.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Input/InputState.h"
#include "Pikzel/Platform/Window.h"
#include "Pikzel/Renderer/Camera.h"
#include "Pikzel/Renderer/Exposure.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Renderer/SwapChain.h"
#include "Pikzel/Scene/AnimationSystem.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/SkyLight.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/ModelInstantiation.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelAssetPipeline/FbxImporter.h"
#include "PikzelAssetPipeline/GltfImporter.h"
#include "PikzelAssetPipeline/ModelSplitter.h"
#include "PikzelAssetPipeline/ImageFile.h"

#include <rtm/matrix4x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <numbers>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace pk = Pikzel;

namespace {

constexpr float s_Pi = std::numbers::pi_v<float>;
constexpr float s_VerticalFov = s_Pi / 3.0f;

// Reference values for the default lighting, used when there is no HDR panorama. Direct
// midday sunlight is around 100,000 lux. A clear sky's luminance is roughly 6% of the sun's
// illuminance (in candela per square metre against lux), and light bounced up from the
// ground a few percent (the ground's share is in the SkyLight's default GroundColor).
constexpr float s_SunIlluminance = 100'000.0f;
constexpr float s_SkyFraction = 0.06f;


constexpr std::string_view s_Usage = "Usage: ModelViewer <model.gltf | model.glb | model.fbx> [--environment <panorama.hdr>] [--ev100 <exposure value>] [--clip <name>] [--speed <factor>] [--root-motion <joint>] [--event <name>@<seconds>] [--show-cascades] [--show-light-clusters] [--show-skeleton] [--d3d12]";


struct Options {
   std::filesystem::path modelPath;
   pk::GraphicsApi api = pk::GraphicsApi::Vulkan;
   // Empty to choose one from the scene's lights.
   std::optional<float> ev100;
   // An HDR panorama to light the model with. Empty for a simple sky and a sun.
   std::filesystem::path environmentPath;
   // Tint each shadow cascade a different colour, to show where they begin and end.
   bool isCascadeViewEnabled = false;
   bool isLightClusterViewEnabled = false;
   // Draw skeletons over the model.
   bool isSkeletonViewEnabled = false;
   // The animation to play. Empty for the first.
   std::string clipName;
   float speed = 1.0f;
   // The joint to take root motion from. Empty for none.
   std::string rootMotionJoint;
   // Events to add to the clip played (or every clip, if none is named).
   std::vector<pk::ClipEvent> events;
};


float
ParseFloat(const std::string_view value) {
   float result = 0.0f;
   const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), result);
   if (error != std::errc() || end != value.data() + value.size()) {
      throw std::runtime_error(std::format("'{}' is not a number. {}", value, s_Usage));
   }
   return result;
}


Options
ParseOptions(const std::span<char*> arguments) {
   Options options;
   for (std::size_t i = 1; i < arguments.size(); ++i) {
      const std::string_view argument = arguments[i];
      if (argument == "--d3d12") {
         options.api = pk::GraphicsApi::D3D12;
      } else if (argument == "--show-cascades") {
         options.isCascadeViewEnabled = true;
      } else if (argument == "--show-light-clusters") {
         options.isLightClusterViewEnabled = true;
      } else if (argument == "--show-skeleton") {
         options.isSkeletonViewEnabled = true;
      } else if (argument == "--environment") {
         if (i + 1 >= arguments.size()) {
            throw std::runtime_error(std::format("--environment needs a file. {}", s_Usage));
         }
         options.environmentPath = arguments[++i];
      } else if (argument == "--ev100") {
         if (i + 1 >= arguments.size()) {
            throw std::runtime_error(std::format("--ev100 needs a value. {}", s_Usage));
         }
         options.ev100 = ParseFloat(arguments[++i]);
      } else if (argument == "--clip") {
         if (i + 1 >= arguments.size()) {
            throw std::runtime_error(std::format("--clip needs a name. {}", s_Usage));
         }
         options.clipName = arguments[++i];
      } else if (argument == "--speed") {
         if (i + 1 >= arguments.size()) {
            throw std::runtime_error(std::format("--speed needs a value. {}", s_Usage));
         }
         options.speed = ParseFloat(arguments[++i]);
      } else if (argument == "--root-motion") {
         if (i + 1 >= arguments.size()) {
            throw std::runtime_error(std::format("--root-motion needs a joint name. {}", s_Usage));
         }
         options.rootMotionJoint = arguments[++i];
      } else if (argument == "--event") {
         const std::string_view event = i + 1 < arguments.size() ? std::string_view(arguments[++i]) : std::string_view();
         const std::size_t at = event.rfind('@');
         if (at == std::string_view::npos || at == 0) {
            throw std::runtime_error(std::format("--event needs a name and a time in seconds, such as FootDown@0.4. {}", s_Usage));
         }
         options.events.push_back({.name = std::string(event.substr(0, at)), .time = ParseFloat(event.substr(at + 1))});
      } else if (argument.starts_with("--")) {
         throw std::runtime_error(std::format("Unknown option '{}'. {}", argument, s_Usage));
      } else {
         options.modelPath = argument;
      }
   }
   if (options.modelPath.empty()) {
      throw std::runtime_error(std::string(s_Usage));
   }
   return options;
}


// A camera that circles a target point: yaw turns it around the vertical axis, pitch tilts
// it up and down, and distance moves it in and out.
class OrbitCamera {
public:
   OrbitCamera(const rtm::vector4f& target, const float distance)
   : m_Target(target)
   , m_Distance(distance)
   , m_MinDistance(distance * 1e-4f) {}

   void Update(const pk::InputState& input, const pk::Window& window) {
      const pk::CursorDelta cursorDelta = input.GetCursorDelta();
      const auto deltaX = static_cast<float>(cursorDelta.x);
      const auto deltaY = static_cast<float>(cursorDelta.y);

      if (input.IsMouseButtonDown(pk::MouseButton::Left)) {
         constexpr float radiansPerPixel = 0.005f;
         m_Yaw -= deltaX * radiansPerPixel;
         // Stop short of straight up or down, where the view direction would be parallel
         // to the up vector and the look-at matrix undefined.
         constexpr float pitchLimit = 0.49f * s_Pi;
         m_Pitch = std::clamp(m_Pitch + deltaY * radiansPerPixel, -pitchLimit, pitchLimit);
      }

      if (input.IsMouseButtonDown(pk::MouseButton::Right) || input.IsMouseButtonDown(pk::MouseButton::Middle)) {
         // Move the target so that the point under the cursor follows it. At the target's
         // distance the view is 2 * distance * tan(fov / 2) high, spread over the window's
         // height in pixels.
         const float windowHeight = static_cast<float>(std::max(window.GetFramebufferSize().height, 1u));
         const float worldPerPixel = 2.0f * m_Distance * std::tan(s_VerticalFov / 2.0f) / windowHeight;
         const auto forward = GetForward();
         const auto right = rtm::vector_normalize3(rtm::vector_cross3(forward, rtm::vector_set(0.0f, 1.0f, 0.0f)));
         const auto up = rtm::vector_cross3(right, forward);
         // Screen y grows downwards, world up is the other way.
         m_Target = rtm::vector_add(m_Target, rtm::vector_mul(right, -deltaX * worldPerPixel));
         m_Target = rtm::vector_add(m_Target, rtm::vector_mul(up, deltaY * worldPerPixel));
      }

      // Each notch moves a fixed fraction of the way in or out, so zooming feels the same
      // whatever the distance.
      const auto scroll = static_cast<float>(input.GetVerticalScroll());
      m_Distance = std::max(m_Distance * std::pow(0.85f, scroll), m_MinDistance);
   }

   rtm::vector4f GetPosition() const {
      const float cosPitch = std::cos(m_Pitch);
      const auto offset = rtm::vector_set(cosPitch * std::sin(m_Yaw), std::sin(m_Pitch), cosPitch * std::cos(m_Yaw));
      return rtm::vector_add(m_Target, rtm::vector_mul(offset, m_Distance));
   }

   rtm::vector4f GetForward() const {
      return rtm::vector_normalize3(rtm::vector_sub(m_Target, GetPosition()));
   }

   rtm::matrix4x4f GetViewMatrix() const {
      return pk::CreateLookAtMatrix(GetPosition(), m_Target, rtm::vector_set(0.0f, 1.0f, 0.0f));
   }

private:
   rtm::vector4f m_Target;
   float m_Distance = 1.0f;
   float m_MinDistance = 0.0f;
   float m_Yaw = 0.6f;
   float m_Pitch = 0.35f;
};

// Adds a sun to the scene: a directional light from high in the sky and to one side, so
// that faces pointing different ways are lit differently. Slightly warm, as sunlight looks
// next to the bluish sky.
//
// A directional light shines down its entity's -Z axis, so the entity is rotated to turn
// -Z towards the sun's direction. The shortest rotation from unit vector a to unit vector b
// is about the axis a x b, by the angle between them. As a quaternion that is
// (sin(angle / 2) * axis, cos(angle / 2)), and normalising (a x b, 1 + a . b) gives exactly
// that: |a x b| = sin(angle) = 2 sin(angle / 2) cos(angle / 2), and
// 1 + a . b = 1 + cos(angle) = 2 cos^2(angle / 2), so both are 2 cos(angle / 2) times what
// they should be.
void
AddSun(pk::Scene& scene) {
   const rtm::vector4f from = rtm::vector_set(0.0f, 0.0f, -1.0f);
   const rtm::vector4f to = rtm::vector_normalize3(rtm::vector_set(-0.4f, -0.8f, -0.45f));
   const rtm::vector4f axis = rtm::vector_cross3(from, to);
   const float w = 1.0f + rtm::vector_dot3(from, to);

   const pk::Entity sun = scene.CreateEntity("Sun");
   scene.Get<pk::Transform>(sun).Rotation = rtm::quat_normalize(rtm::quat_set(rtm::vector_get_x(axis), rtm::vector_get_y(axis), rtm::vector_get_z(axis), w));
   scene.Add<pk::Light>(sun, pk::Light{.Type = pk::LightType::Directional, .Color = {1.0f, 0.96f, 0.9f}, .Intensity = s_SunIlluminance});
}


// Roughly how much light one light delivers to the scene, in lux: what an incident light
// meter held in the scene would read. Point and spot lights are measured at the scene's
// radius, a crude but serviceable stand-in for "where the subject is".
float
EstimateIlluminance(const pk::Light& light, const float sceneRadius) {
   const float intensity = std::ranges::max(light.Color) * light.Intensity;
   if (light.Type == pk::LightType::Directional) {
      return intensity;
   }
   return intensity / (sceneRadius * sceneRadius);
}


// The illuminance, in lux, that an HDR panorama delivers to a horizontal surface facing up:
// the integral of L cos(theta) over the upper hemisphere, summed over the panorama's texels.
// Texel values are taken as luminance in candela per square metre (the photometric
// luminance of linear RGB is 0.2126 R + 0.7152 G + 0.0722 B).
//
// In an equirectangular image every row spans the same angle of latitude, but rows near the
// poles cover less of the sphere: a texel's solid angle is (2 pi / width) (pi / height)
// sin(theta), where theta is the angle from straight up.
float
EstimateEnvironmentIlluminance(const pk::HdrImageData& image) {
   constexpr float pi = std::numbers::pi_v<float>;
   const float texelAngle = (2.0f * pi / static_cast<float>(image.width)) * (pi / static_cast<float>(image.height));
   double illuminance = 0.0;
   for (uint32_t y = 0; y < image.height / 2; ++y) {
      const float theta = (static_cast<float>(y) + 0.5f) / static_cast<float>(image.height) * pi;
      const float weight = std::cos(theta) * std::sin(theta) * texelAngle;
      for (uint32_t x = 0; x < image.width; ++x) {
         const float* texel = &image.texels[(static_cast<std::size_t>(y) * image.width + x) * 4];
         illuminance += (0.2126f * texel[0] + 0.7152f * texel[1] + 0.0722f * texel[2]) * weight;
      }
   }
   return static_cast<float>(illuminance);
}


// Returns the illuminance to expose the camera for, as a photographer with an incident
// light meter would (see Exposure.h): the most that any one source delivers, a light or the
// environment.
//
// This is a one-off choice when the model loads, not automatic exposure: automatic exposure
// measures the rendered image every frame, and needs an HDR render target to measure.
float
ChooseReferenceIlluminance(const pk::Scene& scene, const float sceneRadius, const std::optional<float> environmentIlluminance) {
   float referenceIlluminance = environmentIlluminance.value_or(0.0f);
   scene.Each<const pk::Light>([&](pk::Entity, const pk::Light& light) {
      referenceIlluminance = std::max(referenceIlluminance, EstimateIlluminance(light, sceneRadius));
   });
   // Lights of zero intensity would leave nothing to expose for.
   return std::max(referenceIlluminance, 1e-3f);
}


std::size_t
CountLights(const pk::Scene& scene) {
   std::size_t count = 0;
   scene.Each<const pk::Light>([&](pk::Entity, const pk::Light&) {
      ++count;
   });
   return count;
}


// Gives each Animator the clip and speed asked for, and lists the clips in the log, so that
// their names are there to choose from. InstantiateModel has given each Animator its
// skeleton's first clip.
void
ChooseClips(pk::Scene& scene, const pk::ModelAsset& model, const std::vector<std::pair<pk::AssetId, std::string>>& clips, const Options& options) {
   const auto getName = [&](const pk::AssetId id) {
      const auto it = std::ranges::find(clips, id, &std::pair<pk::AssetId, std::string>::first);
      return it != clips.end() ? it->second : std::string();
   };
   bool isClipFound = options.clipName.empty();
   scene.Each<pk::Animator>([&](const pk::Entity entity, pk::Animator& animator) {
      const pk::Entity skeletonEntity = pk::FindAnimatedSkeleton(scene, entity);
      if (skeletonEntity.IsNull()) {
         return;
      }
      const auto skeleton = std::ranges::find(model.skeletons, scene.Get<pk::SkeletonPose>(skeletonEntity).Skeleton, &pk::ModelSkeleton::skeleton);
      if (skeleton == model.skeletons.end() || skeleton->clips.empty()) {
         return;
      }
      std::string names;
      for (const pk::AssetId clip : skeleton->clips) {
         names += std::format("{}'{}'", names.empty() ? "" : ", ", getName(clip));
         if (!options.clipName.empty() && getName(clip) == options.clipName) {
            animator.Clip = clip;
            isClipFound = true;
         }
      }
      animator.Speed = options.speed;
      PKZL_LOG_INFO("Playing '{}'. The model's clips: {}", getName(animator.Clip), names);
   });
   if (!isClipFound) {
      throw std::runtime_error(std::format("The model has no clip named '{}'", options.clipName));
   }
}


void
Run(const Options& options) {
   std::string extension = options.modelPath.extension().string();
   std::ranges::transform(extension, extension.begin(), [](const unsigned char c) {
      return static_cast<char>(std::tolower(c));
   });
   pk::ModelData model = extension == ".fbx" ? pk::ImportFbx(options.modelPath) : pk::ImportGltf(options.modelPath);
   if (model.vertices.empty()) {
      PKZL_LOG_WARN("The model has no triangles to draw");
   }

   // Root motion and events are import settings, which would normally come from the model's
   // .meta file.
   pk::ModelImportSettings settings;
   settings.rootMotion.joint = options.rootMotionJoint;
   if (!options.events.empty()) {
      for (std::size_t i = 0; i < model.animations.size(); ++i) {
         const std::string& name = model.animations[i].name;
         const std::string clipName = name.empty() ? std::format("Animation {}", i) : name;
         if (options.clipName.empty() || options.clipName == clipName) {
            settings.clips[clipName].events = options.events;
         }
      }
   }

   // The model's parts become assets, held in memory by the asset manager. The model's id
   // would normally come from its .meta file; any new id does here. Nothing is loaded from
   // files, but the manager still needs a pool to load on.
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager assets({}, backgroundJobs);
   pk::ImportedModel imported = pk::SplitModel(std::move(model), pk::GenerateGuid(), options.modelPath.stem().string(), settings);
   for (auto& texture : imported.textures) {
      assets.Add(texture.id, std::move(texture.asset));
   }
   for (auto& material : imported.materials) {
      assets.Add(material.id, std::move(material.asset));
   }
   for (auto& mesh : imported.meshes) {
      assets.Add(mesh.id, std::move(mesh.asset));
   }
   for (auto& skeleton : imported.skeletons) {
      assets.Add(skeleton.id, std::move(skeleton.asset));
   }
   // The clips' names are kept for choosing one with --clip.
   std::vector<std::pair<pk::AssetId, std::string>> clips;
   for (auto& clip : imported.clips) {
      clips.emplace_back(clip.id, clip.asset.name);
      assets.Add(clip.id, std::move(clip.asset));
   }

   pk::Window window({.title = std::format("Model Viewer - {}", options.modelPath.filename().string())});
   pk::GraphicsDevice device({.api = options.api});
   pk::SwapChain swapChain(device, window, {.depthFormat = pk::Format::D32Float});
   pk::SceneRenderer renderer(device, assets, swapChain);
   // The worker threads characters are posed on (see Core/JobPool.h), before the animation
   // system that uses them, so that they outlive it. A model holds one character, or a few, but
   // the pool is sized for a frame's work as a game's would be.
   pk::JobPool frameJobs({.name = "Frame worker", .threadCount = pk::JobPool::GetFrameThreadCount()});
   pk::AnimationSystem animation(assets, frameJobs);

   // The model's nodes become entities, whose MeshInstances name the mesh assets. The
   // renderer uploads those meshes, and their materials and textures, before the first
   // frame, so that the camera can be fitted to them. Skinned meshes are fitted as their
   // skeletons are posed, so the animation system poses them first.
   pk::Scene scene;
   pk::InstantiateModel(scene, imported.model.asset);
   ChooseClips(scene, imported.model.asset, clips, options);
   scene.UpdateWorldTransforms();
   animation.LoadAssets(scene);
   animation.Update(scene, 0.0f);
   renderer.LoadAssets(scene);

   const pk::BoundingBox bounds = renderer.ComputeBounds(scene).value_or(pk::BoundingBox{rtm::vector_set(-1.0f), rtm::vector_set(1.0f)});
   const auto center = rtm::vector_mul(rtm::vector_add(bounds.min, bounds.max), 0.5f);
   const float radius = std::max(0.5f * static_cast<float>(rtm::vector_length3(rtm::vector_sub(bounds.max, bounds.min))), 1e-3f);
   // Far enough back for a sphere of this radius to fill the view vertically, with a margin.
   OrbitCamera camera(center, 1.1f * radius / std::sin(s_VerticalFov / 2.0f));

   // The environment: a panorama, or a sky whose brightness follows the scene's lights.
   std::optional<pk::HdrImageData> panorama;
   if (!options.environmentPath.empty()) {
      panorama = pk::DecodeHdrImage(pk::Filesystem::ReadBinaryFile(options.environmentPath));
      PKZL_LOG_INFO("Environment '{}': {}x{}", options.environmentPath.filename().string(), panorama->width, panorama->height);
   }
   const std::optional<float> environmentIlluminance = panorama ? std::optional(EstimateEnvironmentIlluminance(*panorama)) : std::nullopt;

   // A model without lights, lit by the default sky rather than a panorama, gets a sun. (A
   // panorama brings its own sun, if it has one.)
   if (CountLights(scene) == 0 && !environmentIlluminance) {
      AddSun(scene);
      scene.UpdateWorldTransforms();
      PKZL_LOG_INFO("The model has no lights. Lighting it with a sun of {:.0f} lux.", s_SunIlluminance);
   }

   const float referenceIlluminance = ChooseReferenceIlluminance(scene, radius, environmentIlluminance);
   const float ev100 = options.ev100.value_or(pk::ComputeMeteredEv100(referenceIlluminance));
   PKZL_LOG_INFO("{} light(s), exposure EV100 {:.1f}{}", CountLights(scene), ev100, options.ev100 ? "" : " (pass --ev100 to change it)");

   // The skyLight is part of the scene, like the lights. A panorama's texels were taken as
   // luminance when estimating its illuminance, so its intensity is 1.
   const pk::Entity skyLightEntity = scene.CreateEntity("Sky Light");
   pk::SkyLight& skyLight = scene.Add<pk::SkyLight>(skyLightEntity);
   if (panorama) {
      skyLight.Panorama = pk::GenerateGuid();
      skyLight.Intensity = 1.0f;
      assets.Add(skyLight.Panorama, pk::EnvironmentAsset{.name = options.environmentPath.stem().string(), .panorama = std::move(*panorama)});
      panorama.reset();
   } else {
      // The sky stands in for light from everywhere other than the lights: blue sky, and
      // light bounced off the ground. It is tied to the brightest light, so a scene lit only
      // by small lights of its own does not drown in a sun-strength sky.
      skyLight.Intensity = referenceIlluminance * s_SkyFraction;
   }
   scene.UpdateWorldTransforms();

   PKZL_LOG_INFO("{} entities. Left drag to orbit, right or middle drag to pan, scroll to zoom.", scene.GetEntityCount());

   // With reversed-Z and an infinite far plane, the near plane can be very close without
   // hurting depth precision much. Scaling it with the model keeps tiny and huge models
   // alike usable.
   const float nearDistance = radius * 1e-3f;

   pk::InputState input;
   auto lastFrameTime = std::chrono::steady_clock::now();
   while (!window.ShouldClose()) {
      PKZL_PROFILE_FRAME();
      pk::Window::PollEvents();

      if (window.IsMinimized()) {
         pk::Window::WaitEvents();
         continue;
      }

      input.Update(window.ConsumeInputFrame());
      camera.Update(input, window);

      auto frame = swapChain.BeginFrame();
      if (!frame) {
         continue;
      }

      // Clips play in real time. A long frame (the window was dragged, say) is not allowed to
      // jump them far ahead. Root motion moves characters' Transforms, as a game's own code
      // would, so world transforms are recomputed every frame.
      const auto now = std::chrono::steady_clock::now();
      const float deltaTime = std::min(std::chrono::duration<float>(now - lastFrameTime).count(), 0.1f);
      lastFrameTime = now;
      animation.Update(scene, deltaTime);
      animation.ApplyRootMotion(scene);
      scene.Each<const pk::Animator>([](pk::Entity, const pk::Animator& animator) {
         for (const pk::AnimationEvent& event : animator.Events) {
            PKZL_LOG_INFO("Event '{}'", event.name);
         }
      });
      scene.UpdateWorldTransforms();

      renderer.BeginFrame(scene, frame->commandList, frame->inFlightIndex);
      renderer.Render(
         scene,
         {
            .viewMatrix = camera.GetViewMatrix(),
            .position = camera.GetPosition(),
            .forward = camera.GetForward(),
            .verticalFov = s_VerticalFov,
            .nearDistance = nearDistance,
            .ev100 = ev100,
            .isCascadeViewEnabled = options.isCascadeViewEnabled,
            .isLightClusterViewEnabled = options.isLightClusterViewEnabled,
            .isSkeletonViewEnabled = options.isSkeletonViewEnabled,
         },
         *frame
      );
      swapChain.EndFrame();
   }

   device.WaitIdle();
}

}


int
main(const int argc, char* argv[]) {
   pk::Log::Init();

   int exitCode = 0;
   try {
      Run(ParseOptions(std::span(argv, static_cast<std::size_t>(argc))));
   } catch (const std::exception& e) {
      PKZL_LOG_FATAL("{}", e.what());
      exitCode = 1;
   }

   pk::Log::Shutdown();
   return exitCode;
}
