#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Animation/AnimationIK.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Scene/AnimationSystem.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/ModelInstantiation.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelAssetPipeline/ModelSplitter.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <string>
#include <utility>
#include <vector>

namespace pk = Pikzel;

// The animation system poses characters on the job pool it is given (see "Threading" in
// Scene/AnimationSystem.h).

namespace {

const pk::AssetId s_ModelId{.High = 7, .Low = 1};
const pk::AssetId s_LayeredGraphId{.High = 7, .Low = 2};
const pk::AssetId s_ReachGraphId{.High = 7, .Low = 3};
const pk::AssetId s_ArmMaskId{.High = 7, .Low = 4};

rtm::vector4f
RotationAbout(const rtm::vector4f& axis, const float angle) {
   return rtm::quat_to_vector(rtm::quat_from_axis_angle(axis, angle));
}


// A character of five joints, Hips, Spine and an arm of Arm, Forearm and Hand, below a Root node
// that is not a joint, with two clips: "Walk", which carries the hips forward a metre a second
// (taken out as root motion) and sways the spine, and "Wave", which swings the arm. extraJointCount more joints hang in a chain
// from the hand, still in both clips, to give the character as many joints as a real one.
pk::ImportedModel
ImportCharacter(const int extraJointCount) {
   pk::ModelData model;
   for (int i = 0; i < 3; ++i) {
      model.vertices.push_back({.position = {float(i), 0.0f, 0.0f}});
      model.skinVertices.push_back({.joints = {0, 0, 0, 0}, .weights = {1.0f, 0.0f, 0.0f, 0.0f}});
   }
   model.indices = {0, 1, 2};
   model.meshes.push_back({.name = "Body", .submeshes = {{.firstIndex = 0, .indexCount = 3, .baseVertex = 0, .vertexCount = 3}}, .isSkinned = true});
   std::vector<std::string> names = {"Root", "Hips", "Spine", "Arm", "Forearm", "Hand"};
   std::vector<rtm::vector4f> offsets = {rtm::vector_zero(), rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(0.0f, 0.5f, 0.0f), rtm::vector_set(0.3f, 0.4f, 0.0f), rtm::vector_set(0.3f, 0.0f, 0.0f), rtm::vector_set(0.25f, 0.0f, 0.0f)};
   for (int i = 0; i < extraJointCount; ++i) {
      names.push_back(std::format("Finger{}", i));
      offsets.push_back(rtm::vector_set(0.01f, 0.0f, 0.0f));
   }
   pk::SkinData skin{.name = "Skin"};
   for (uint32_t joint = 1; joint < names.size(); ++joint) {
      skin.joints.push_back(joint);
      skin.inverseBindMatrices.push_back(rtm::matrix_identity());
   }
   model.skins.push_back(std::move(skin));
   const uint32_t bodyNode = static_cast<uint32_t>(names.size());
   model.nodes.resize(names.size() + 1);
   for (std::size_t i = 0; i < names.size(); ++i) {
      pk::NodeData& node = model.nodes[i];
      node.name = names[i];
      node.localTransform = {rtm::quat_identity(), offsets[i], rtm::vector_set(1.0f)};
      if (i > 0) {
         node.parent = static_cast<uint32_t>(i - 1);
      }
      if (i + 1 < names.size()) {
         node.children = {static_cast<uint32_t>(i + 1)};
      }
   }
   model.nodes[bodyNode] = {.name = "Body", .localTransform = {rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0f)}, .mesh = 0, .skin = 0};
   model.rootNodes = {0, bodyNode};

   const rtm::vector4f up = rtm::vector_set(0.0f, 1.0f, 0.0f);
   const rtm::vector4f forward = rtm::vector_set(0.0f, 0.0f, 1.0f);
   pk::AnimationData walk{.name = "Walk"};
   walk.channels.push_back({.node = 1, .path = pk::AnimationPath::Translation, .times = {0.0f, 1.0f}, .values = {rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(0.0f, 1.0f, 1.0f)}});
   walk.channels.push_back({.node = 2, .path = pk::AnimationPath::Rotation, .times = {0.0f, 0.5f, 1.0f}, .values = {RotationAbout(up, -0.3f), RotationAbout(up, 0.3f), RotationAbout(up, -0.3f)}});
   walk.channels.push_back({.node = 3, .path = pk::AnimationPath::Rotation, .times = {0.0f, 0.5f, 1.0f}, .values = {RotationAbout(forward, -1.0f), RotationAbout(forward, -0.8f), RotationAbout(forward, -1.0f)}});
   model.animations.push_back(std::move(walk));
   pk::AnimationData wave{.name = "Wave"};
   wave.channels.push_back({.node = 3, .path = pk::AnimationPath::Rotation, .times = {0.0f, 0.4f, 0.8f}, .values = {RotationAbout(forward, 1.0f), RotationAbout(forward, 1.4f), RotationAbout(forward, 1.0f)}});
   wave.channels.push_back({.node = 4, .path = pk::AnimationPath::Rotation, .times = {0.0f, 0.4f, 0.8f}, .values = {RotationAbout(forward, 0.2f), RotationAbout(forward, 1.2f), RotationAbout(forward, 0.2f)}});
   model.animations.push_back(std::move(wave));

   pk::ModelImportSettings settings;
   settings.rootMotion = {.joint = "Hips"};
   return pk::SplitModel(model, s_ModelId, "Character", settings);
}


// A crowd of characters, each posed differently: a third play a clip, a third a graph that lays
// the wave over the walk through a mask on the arm, and a third a graph that walks with an IK node
// reaching the hand for a target entity. Characters start at different times and speeds and
// with different inputs, so that no two poses are the same.
struct Crowd {
   pk::JobPool backgroundJobs{{.name = "Background worker", .threadCount = 2}};
   pk::AssetManager assets{{}, backgroundJobs};
   pk::Scene scene;
   std::vector<pk::Entity> characters;
   std::vector<pk::Entity> skeletons;
   std::vector<pk::Entity> targets;

   explicit Crowd(const int characterCount, const int extraJointCount = 0) {
      pk::ImportedModel imported = ImportCharacter(extraJointCount);
      const pk::AssetId skeletonId = imported.skeletons[0].id;
      const pk::AssetId walkId = imported.clips[0].id;
      const pk::AssetId waveId = imported.clips[1].id;
      assets.Add(skeletonId, std::move(imported.skeletons[0].asset));
      assets.Add(walkId, std::move(imported.clips[0].asset));
      assets.Add(waveId, std::move(imported.clips[1].asset));
      assets.Add(s_ArmMaskId, pk::BoneMaskAsset{.name = "Arm", .skeleton = skeletonId, .mask = {.weights = {{"Arm", 1.0f}, {"Forearm", 1.0f}, {"Hand", 0.5f}}}});

      // Walk (clip 0) at the speed of input "pace" (slot 0), with Wave (clip 1) at a constant
      // speed (slot 2) laid over it through the arm mask, at the weight of input "wave" (slot 1).
      {
         const pk::AnimationGraphNode walk{.kind = pk::AnimationNodeKind::PlayClip, .clip = 0, .value = 0, .state = 0};
         const pk::AnimationGraphNode wave{.kind = pk::AnimationNodeKind::PlayClip, .clip = 1, .value = 2, .state = 1};
         const pk::AnimationGraphNode layer{.kind = pk::AnimationNodeKind::LayeredBlend, .value = 1, .inputs = {0, 1}, .mask = 0};
         const std::vector<pk::AnimationGraphInput> inputs = {{.name = "pace", .defaultValue = 1.0f}, {.name = "wave", .defaultValue = 1.0f}};
         assets.Add(s_LayeredGraphId, pk::AnimationGraphAsset{.name = "Layered", .graph = pk::CompiledAnimationGraph({walk, wave, layer}, 2, {walkId, waveId}, inputs, {1.3f}, {}, {s_ArmMaskId})});
      }
      // Walk (clip 0) at a constant speed (slot 0), with a FABRIK from the arm to the hand at a
      // constant weight (slot 1) reaching for target input "reach", from a Target Transform
      // (position in slots 2 to 4, rotation in 5 to 8).
      {
         const pk::AnimationGraphNode walk{.kind = pk::AnimationNodeKind::PlayClip, .clip = 0, .value = 0, .state = 0};
         const pk::AnimationGraphNode ik{.kind = pk::AnimationNodeKind::IK, .value = 1, .inputs = {0, pk::NoAnimationNode}, .ik = 0};
         const pk::AnimationIK fabrik{.solver = pk::IKSolverKind::Fabrik, .joints = {"Arm", "Hand"}, .position = {.slot = 2, .target = 0}};
         const std::vector<float> constants = {1.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
         assets.Add(s_ReachGraphId, pk::AnimationGraphAsset{.name = "Reach", .graph = pk::CompiledAnimationGraph({walk, ik}, 1, {walkId}, {}, constants, {}, {}, {}, {}, {fabrik}, {"reach"}, {}, {{.target = 0, .position = 2, .rotation = 5}})});
      }

      for (int i = 0; i < characterCount; ++i) {
         const float f = static_cast<float>(i);
         const pk::Entity character = pk::InstantiateModel(scene, imported.model.asset);
         scene.Get<pk::Transform>(character).Translation = rtm::vector_set(2.0f * static_cast<float>(i % 10), 0.0f, 2.0f * static_cast<float>(i / 10));
         pk::Animator& animator = scene.Get<pk::Animator>(character);
         animator.Time = std::fmod(0.13f * f, 1.0f);
         animator.Speed = 0.6f + 0.05f * static_cast<float>(i % 9);
         if (i % 3 == 0) {
            animator.Clip = i % 2 == 0 ? walkId : waveId;
         } else if (i % 3 == 1) {
            animator.Graph = s_LayeredGraphId;
            animator.Inputs = {{"pace", 0.5f + 0.1f * static_cast<float>(i % 7)}, {"wave", 0.2f + 0.1f * static_cast<float>(i % 8)}};
         } else {
            animator.Graph = s_ReachGraphId;
            const pk::Entity target = scene.CreateEntity("Target");
            scene.Get<pk::Transform>(target).Translation = rtm::vector_add(scene.Get<pk::Transform>(character).Translation, rtm::vector_set(0.6f, 1.6f, 0.3f));
            animator.Targets["reach"] = scene.Get<const pk::Id>(target);
            targets.push_back(target);
         }
         characters.push_back(character);
         skeletons.push_back(pk::FindAnimatedSkeleton(scene, character));
      }
   }

   // Plays frameCount frames at 60 Hz: the targets move, every character is posed and moved by
   // its root motion, as World does.
   void Play(pk::AnimationSystem& animation, const int frameCount) {
      for (int frame = 0; frame < frameCount; ++frame) {
         for (std::size_t i = 0; i < targets.size(); ++i) {
            pk::Transform& transform = scene.Get<pk::Transform>(targets[i]);
            transform.Translation = rtm::vector_add(transform.Translation, rtm::vector_set(0.01f * std::sin(static_cast<float>(frame + i)), 0.0f, 0.02f));
         }
         animation.Update(scene, 1.0f / 60.0f);
         animation.ApplyRootMotion(scene);
      }
   }

   // Every joint of every pose, every Animator's time and every character's Transform, as the
   // bits of their floats, so that a comparison is exact (and -0 differs from 0).
   std::vector<uint32_t> GetState() const {
      std::vector<uint32_t> state;
      const auto add = [&](const rtm::vector4f& value) {
         std::array<float, 4> floats{};
         rtm::vector_store(value, floats.data());
         for (const float f : floats) {
            state.push_back(std::bit_cast<uint32_t>(f));
         }
      };
      for (std::size_t i = 0; i < characters.size(); ++i) {
         for (const rtm::vqvf& joint : scene.Get<pk::SkeletonPose>(skeletons[i]).ModelPose) {
            add(joint.translation);
            add(rtm::quat_to_vector(joint.rotation));
            add(joint.scale);
         }
         const pk::Animator& animator = scene.Get<pk::Animator>(characters[i]);
         state.push_back(std::bit_cast<uint32_t>(animator.Time));
         const pk::Transform& transform = scene.Get<pk::Transform>(characters[i]);
         add(transform.Translation);
         add(rtm::quat_to_vector(transform.Rotation));
      }
      return state;
   }
};

}


TEST_CASE("Animation gives exactly the same poses on any number of threads", "[Scene][animation][jobs]") {
   // Bit for bit, not within a tolerance: each character is posed from its own state alone, so
   // which thread posed it, and in what order, must make no difference at all.
   constexpr int characterCount = 60;
   constexpr int frameCount = 40;
   std::vector<uint32_t> reference;
   {
      Crowd crowd(characterCount);
      pk::JobPool jobs;
      pk::AnimationSystem animation(crowd.assets, jobs);
      animation.LoadAssets(crowd.scene);
      crowd.Play(animation, frameCount);
      reference = crowd.GetState();

      // The crowd did move: the comparison would prove little if every character stood at rest.
      // Each of the three kinds of character poses its arm away from where it rests, and the
      // reaching ones solved their IK.
      for (std::size_t i = 0; i < 3; ++i) {
         CAPTURE(i);
         const pk::SkeletonPose& pose = crowd.scene.Get<pk::SkeletonPose>(crowd.skeletons[i]);
         REQUIRE(pose.ModelPose.size() == 5);
         CHECK(rtm::vector_distance3(pose.ModelPose[4].translation, rtm::vector_set(0.85f, 1.9f, 0.0f)) > 0.05f);
      }
      CHECK(animation.InspectIK(crowd.scene, crowd.characters[2]).size() == 1);
      CHECK(rtm::vector_get_z(crowd.scene.Get<pk::Transform>(crowd.characters[0]).Translation) > 0.1f);
   }

   const uint32_t threadCount = GENERATE(1u, 3u, 8u);
   CAPTURE(threadCount);
   Crowd crowd(characterCount);
   pk::JobPool jobs({.threadCount = threadCount});
   pk::AnimationSystem animation(crowd.assets, jobs);
   animation.LoadAssets(crowd.scene);
   crowd.Play(animation, frameCount);
   CHECK(crowd.GetState() == reference);
}


TEST_CASE("Animation speed with and without workers", "[.][Scene][animation][benchmark]") {
   // Hidden: run it by name, in a release build, to see what the workers buy. A crowd of 1,000
   // characters of 65 joints, about a Mixamo character's (a third playing clips, a third layered
   // graphs, a third IK), each Update timed over 120 frames.
   const auto measure = [](const uint32_t threadCount) {
      Crowd crowd(1000, 60);
      pk::JobPool jobs({.threadCount = threadCount});
      pk::AnimationSystem animation(crowd.assets, jobs);
      animation.LoadAssets(crowd.scene);
      // The first update makes the graph instances and resolves masks and chains, which is not
      // what is being measured.
      animation.Update(crowd.scene, 1.0f / 60.0f);
      const auto start = std::chrono::steady_clock::now();
      for (int frame = 0; frame < 120; ++frame) {
         animation.Update(crowd.scene, 1.0f / 60.0f);
      }
      const std::chrono::duration<double, std::milli> elapsed = std::chrono::steady_clock::now() - start;
      return elapsed.count() / 120.0;
   };
   const double serial = measure(0);
   for (const uint32_t threadCount : {1u, 3u, 7u, 15u, pk::JobPool::GetFrameThreadCount()}) {
      const double parallel = measure(threadCount);
      WARN(std::format("Animation update, 1,000 characters: {:.2f} ms on one thread, {:.2f} ms with {} workers ({:.1f}x)", serial, parallel, threadCount, serial / parallel));
   }
}
