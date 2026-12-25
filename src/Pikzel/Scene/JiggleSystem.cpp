#include "Pikzel/Scene/JiggleSystem.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/ParallelFor.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/IK/IKChain.h"
#include "Pikzel/Scene/AnimationSystem.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/JiggleBones.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <format>
#include <optional>

namespace Pikzel {

namespace {

// Chains are cheap to simulate, so many characters share a job.
constexpr std::size_t s_CharactersPerRange = 16;

constexpr float s_Gravity = 9.81f;


// Points and rotations between world space and the skeleton's model space, through the skeleton
// entity's world transform (as CombineTransforms places a child: scaled, turned, then moved).
rtm::vector4f
ModelToWorldPoint(const Transform& skeletonWorld, const rtm::vector4f& point) {
   return rtm::vector_add(skeletonWorld.Translation, rtm::quat_mul_vector3(rtm::vector_mul(point, skeletonWorld.Scale), skeletonWorld.Rotation));
}


rtm::vector4f
WorldToModelPoint(const Transform& skeletonWorld, const rtm::vector4f& point) {
   return rtm::vector_div(rtm::quat_mul_vector3(rtm::vector_sub(point, skeletonWorld.Translation), rtm::quat_conjugate(skeletonWorld.Rotation)), skeletonWorld.Scale);
}


rtm::quatf
ModelToWorldRotation(const Transform& skeletonWorld, const rtm::quatf& rotation) {
   return rtm::quat_normalize(rtm::quat_mul(rotation, skeletonWorld.Rotation));
}


// A world space rotation as the same rotation in the skeleton's model space: R_model = R · T · R⁻¹
// (RTM order: R applied first), to be applied after a model space rotation.
rtm::quatf
WorldToModelRotation(const Transform& skeletonWorld, const rtm::quatf& rotation) {
   return rtm::quat_normalize(rtm::quat_mul(rtm::quat_mul(skeletonWorld.Rotation, rotation), rtm::quat_conjugate(skeletonWorld.Rotation)));
}


// The joint names a Body is resolved from, in the order Body::names keeps them.
bool
IsResolvedFrom(const std::vector<std::string>& names, const JiggleBones& jiggle) {
   if (names.size() != jiggle.Chains.size() * 2 + jiggle.Colliders.size()) {
      return false;
   }
   std::size_t i = 0;
   for (const JiggleBonesChain& chain : jiggle.Chains) {
      if (names[i++] != chain.Start || names[i++] != chain.End) {
         return false;
      }
   }
   for (const JiggleBonesCollider& collider : jiggle.Colliders) {
      if (names[i++] != collider.Joint) {
         return false;
      }
   }
   return true;
}

}


JiggleSystem::JiggleSystem(JobPool& jobs)
: m_Jobs(jobs) {}


void
JiggleSystem::Resolve(Body& body, const JiggleBones& jiggle, const SkeletonAsset& skeletonAsset, const Id id) {
   const Skeleton& skeleton = skeletonAsset.skeleton;
   const std::span<const uint16_t> parents = skeleton.GetParents();
   for (const JiggleBonesChain& chain : jiggle.Chains) {
      body.names.push_back(chain.Start);
      body.names.push_back(chain.End);
   }
   for (const JiggleBonesCollider& collider : jiggle.Colliders) {
      body.names.push_back(collider.Joint);
   }

   std::string problem;
   std::vector<ResolvedChain> chains;
   for (const JiggleBonesChain& chain : jiggle.Chains) {
      const std::optional<uint16_t> start = skeleton.FindJoint(chain.Start);
      const std::optional<uint16_t> end = skeleton.FindJoint(chain.End);
      if (!start) {
         problem = std::format("The skeleton has no start joint '{}'", chain.Start);
         break;
      }
      if (!end) {
         problem = std::format("The skeleton has no end joint '{}'", chain.End);
         break;
      }
      std::vector<uint16_t> joints = FindChain(parents, *start, *end);
      if (joints.empty()) {
         problem = std::format("The start '{}' is not above the end '{}'", chain.Start, chain.End);
         break;
      }
      // The tip continues the bone above the end joint, so the end needs a parent.
      if (parents[*end] == NoParent) {
         problem = std::format("The end '{}' is the skeleton's root, with no bone above it to continue", chain.End);
         break;
      }
      chains.push_back({.joints = std::move(joints)});
   }
   std::vector<uint16_t> colliderJoints;
   for (const JiggleBonesCollider& collider : jiggle.Colliders) {
      if (!problem.empty()) {
         break;
      }
      const std::optional<uint16_t> joint = skeleton.FindJoint(collider.Joint);
      if (!joint) {
         problem = std::format("The skeleton has no collider joint '{}'", collider.Joint);
         break;
      }
      colliderJoints.push_back(*joint);
   }

   if (!problem.empty()) {
      if (m_Reported.insert(id).second) {
         PKZL_CORE_LOG_WARN("JiggleBones of entity {} simulates no chains on skeleton '{}': {}", id, skeletonAsset.name, problem);
      }
      return;
   }
   body.chains = std::move(chains);
   body.colliderJoints = std::move(colliderJoints);
   body.colliders.resize(body.colliderJoints.size());
   body.debug.chains.resize(body.chains.size());
}


bool
JiggleSystem::Update(Scene& scene, AnimationSystem& animation, const float deltaTime) {
   PKZL_PROFILE_FUNCTION();
   ++m_UpdateCount;
   m_Characters.clear();

   // Gather (serial): find each character's skeleton and resolve its chains.
   scene.Each<const JiggleBones>([&](const Entity entity, const JiggleBones& jiggle) {
      const Id id = scene.Get<const Id>(entity);
      if (jiggle.Chains.empty()) {
         return;
      }
      const Entity skeletonEntity = FindAnimatedSkeleton(scene, entity);
      if (skeletonEntity.IsNull()) {
         if (m_Reported.insert(id).second) {
            PKZL_CORE_LOG_WARN("JiggleBones of entity {} has no skeleton to move: there is no SkeletonPose on its entity or below it", id);
         }
         return;
      }
      SkeletonPose& pose = scene.Get<SkeletonPose>(skeletonEntity);
      const SkeletonAsset* skeletonAsset = pose.PoseSkeleton.IsNull() ? nullptr : animation.FindSkeleton(pose.PoseSkeleton);
      if (skeletonAsset == nullptr || pose.ModelPose.size() != skeletonAsset->skeleton.GetJointCount()) {
         return;
      }

      // The chains, resolved again (and so restarted) when the skeleton or their joints change.
      Body& body = m_Bodies[id];
      if (body.skeleton != pose.PoseSkeleton || !IsResolvedFrom(body.names, jiggle)) {
         body = {.skeleton = pose.PoseSkeleton};
         Resolve(body, jiggle, *skeletonAsset, id);
      }
      body.lastUpdate = m_UpdateCount;
      if (body.chains.empty()) {
         return;
      }
      m_Characters.push_back({.jiggle = &jiggle, .pose = &pose, .body = &body, .parents = skeletonAsset->skeleton.GetParents(), .skeletonWorld = scene.ComputeWorldTransform(skeletonEntity)});
   });

   // Simulate (parallel): each character writes only its own SkeletonPose and Body.
   ParallelFor(m_Jobs, m_Characters.size(), s_CharactersPerRange, [&](const std::size_t begin, const std::size_t end) {
      PKZL_PROFILE_SCOPE("Simulate jiggle chains");
      for (std::size_t i = begin; i < end; ++i) {
         Simulate(m_Characters[i], deltaTime);
      }
   });
   const bool isPosed = !m_Characters.empty();
   m_Characters.clear();

   // Characters not seen this update are gone, or have no JiggleBones any more.
   std::erase_if(m_Bodies, [&](const auto& body) {
      return body.second.lastUpdate != m_UpdateCount;
   });
   return isPosed;
}


void
JiggleSystem::Simulate(const Character& character, const float deltaTime) {
   const JiggleBones& jiggle = *character.jiggle;
   Body& body = *character.body;
   std::vector<rtm::vqvf>& pose = character.pose->ModelPose;
   const Transform& skeletonWorld = character.skeletonWorld;

   // The colliders, placed on their joints as the pose has them before any chain moves.
   body.debug.colliderJoints.resize(body.colliderJoints.size());
   for (std::size_t i = 0; i < body.colliderJoints.size(); ++i) {
      const JiggleBonesCollider& collider = jiggle.Colliders[i];
      const rtm::vqvf& joint = pose[body.colliderJoints[i]];
      const rtm::vector4f origin = ModelToWorldPoint(skeletonWorld, joint.translation);
      const rtm::quatf rotation = ModelToWorldRotation(skeletonWorld, joint.rotation);
      body.colliders[i] = {
         .start = rtm::vector_add(origin, rtm::quat_mul_vector3(rtm::vector_load3(collider.Start.data()), rotation)),
         .end = rtm::vector_add(origin, rtm::quat_mul_vector3(rtm::vector_load3(collider.End.data()), rotation)),
         .radius = std::max(collider.Radius, 0.0f),
      };
      body.debug.colliderJoints[i] = {.Translation = origin, .Rotation = rotation};
   }
   body.debug.colliders = body.colliders;

   for (std::size_t c = 0; c < body.chains.size(); ++c) {
      ResolvedChain& chain = body.chains[c];
      const JiggleBonesChain& settings = jiggle.Chains[c];
      const std::vector<uint16_t>& joints = chain.joints;
      const std::size_t boneCount = joints.size();

      // 1. The animated chain in world space: its start, and a bone from each joint to the next,
      // the last to the tip, which continues the bone above the end joint (see JiggleBonesChain).
      const rtm::vector4f root = ModelToWorldPoint(skeletonWorld, pose[joints[0]].translation);
      body.bones.resize(boneCount);
      for (std::size_t bone = 0; bone + 1 < boneCount; ++bone) {
         body.bones[bone] = rtm::vector_sub(ModelToWorldPoint(skeletonWorld, pose[joints[bone + 1]].translation), ModelToWorldPoint(skeletonWorld, pose[joints[bone]].translation));
      }
      const uint16_t last = joints.back();
      const uint16_t aboveLast = character.parents[last];
      const rtm::vector4f lastBone = rtm::vector_sub(ModelToWorldPoint(skeletonWorld, pose[last].translation), ModelToWorldPoint(skeletonWorld, pose[aboveLast].translation));
      const rtm::vector4f lastBoneInParent = rtm::quat_mul_vector3(lastBone, rtm::quat_conjugate(ModelToWorldRotation(skeletonWorld, pose[aboveLast].rotation)));
      body.bones.back() = rtm::quat_mul_vector3(lastBoneInParent, ModelToWorldRotation(skeletonWorld, pose[last].rotation));

      // 2 and 3. Restarted at rest on its first update and after a teleport, then simulated.
      if (!chain.state.IsStarted(boneCount) || rtm::vector_distance3(root, chain.state.root) > jiggle.ResetDistance) {
         ResetJiggleChain(chain.state, root, body.bones);
      }
      const JiggleSettings jiggleSettings{
         .gravity = rtm::vector_set(0.0f, -s_Gravity * settings.GravityScale, 0.0f),
         .frequency = settings.Frequency,
         .dampingRatio = settings.DampingRatio,
         .maxAngle = settings.MaxAngle,
         .radius = settings.Radius,
      };
      StepJiggleChain(chain.state, root, body.bones, body.colliders, jiggleSettings, deltaTime);

      // 4. Each joint turned by its swing and moved to where the bone above it now ends.
      body.swings.resize(boneCount);
      body.ends.resize(boneCount);
      PoseJiggleChain(chain.state, root, body.bones, jiggle.Weight, body.swings, body.ends);
      body.before.clear();
      body.solved.clear();
      for (std::size_t i = 0; i < boneCount; ++i) {
         const rtm::vqvf& transform = pose[joints[i]];
         body.before.push_back(transform);
         const rtm::vector4f translation = i == 0 ? transform.translation : WorldToModelPoint(skeletonWorld, body.ends[i - 1]);
         const rtm::quatf rotation = rtm::quat_normalize(rtm::quat_mul(transform.rotation, WorldToModelRotation(skeletonWorld, body.swings[i])));
         body.solved.push_back(rtm::vqv_set(rotation, translation, transform.scale));
      }
      ApplyChainToModelPose(character.parents, joints, body.before, body.solved, pose);

      std::vector<rtm::vector4f>& debugChain = body.debug.chains[c];
      debugChain.assign(1, root);
      debugChain.insert(debugChain.end(), body.ends.begin(), body.ends.end());
   }
}


void
JiggleSystem::Clear() {
   m_Bodies.clear();
   m_Reported.clear();
}


void
JiggleSystem::InvalidateAssets(const std::span<const AssetId> ids) {
   std::erase_if(m_Bodies, [&](const auto& body) {
      if (!std::ranges::contains(ids, body.second.skeleton)) {
         return false;
      }
      // Joints the new skeleton does not have are reported afresh.
      m_Reported.erase(body.first);
      return true;
   });
}


JiggleDebug
JiggleSystem::Inspect(const Scene& scene, const Entity entity) const {
   if (entity.IsNull() || !scene.IsValid(entity)) {
      return {};
   }
   const auto found = m_Bodies.find(scene.Get<const Id>(entity));
   if (found == m_Bodies.end() || found->second.chains.empty()) {
      return {};
   }
   return found->second.debug;
}

}
