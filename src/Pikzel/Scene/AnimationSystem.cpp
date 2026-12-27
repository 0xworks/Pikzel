#include "Pikzel/Scene/AnimationSystem.h"
#include "Pikzel/Animation/AnimationIK.h"
#include "Pikzel/Animation/Blend.h"
#include "Pikzel/Animation/BoneMask.h"
#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/MotionWarping.h"
#include "Pikzel/Animation/Playback.h"
#include "Pikzel/Animation/Retarget.h"
#include "Pikzel/Animation/RootMotion.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/ParallelFor.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Socket.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/IKJointLimits.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/matrix3x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <exception>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

Transform
ToTransform(const rtm::vqvf& transform) {
   return Transform{.Translation = transform.translation, .Rotation = transform.rotation, .Scale = transform.scale};
}


rtm::vqvf
ToVqv(const Transform& transform) {
   return rtm::vqv_set(transform.Rotation, transform.Translation, transform.Scale);
}


template<typename T>
void
Wait(AssetHandle<T>& handle) {
   try {
      handle.Wait();
   } catch (const std::exception&) {
      // Logged by the asset manager. The Animator is left without it.
   }
}


// The transform from entity's space to ancestor's: the Transforms of entity and of each of
// its ancestors below ancestor, combined, with the joints of any attached to joints. Identity
// when entity is ancestor, which must be entity or one of its ancestors.
Transform
FindTransformToAncestor(const Scene& scene, const Entity entity, const Entity ancestor) {
   Transform toAncestor;
   for (Entity current = entity; current != ancestor; current = scene.GetParent(current)) {
      PKZL_CORE_ASSERT(!current.IsNull(), "FindTransformToAncestor() needs an ancestor of the entity");
      toAncestor = CombineTransforms(toAncestor, scene.Get<Transform>(current));
      if (const Socket* socket = scene.TryGet<Socket>(current)) {
         toAncestor = CombineTransforms(toAncestor, socket->JointTransform);
      }
   }
   return toAncestor;
}


// How many characters each range of the evaluate step holds (see ParallelFor). Small ranges
// balance characters of uneven cost (one with IK and layers beside one playing a clip) across
// threads best, and spread even a small cast over several threads; each range costs a claim from
// ParallelFor's counter and its scratch buffers' allocations. Posing a character of 65 joints takes
// a few microseconds in a release build, and ranges of one made the evaluate step's total work
// about 10% more than ranges of 16, so four is a middle way.
constexpr std::size_t s_CharactersPerRange = 4;


// The world space transform of the Animator's target input of the name, if it has one: a fixed
// transform gameplay set, or else the transform of an entity that still exists.
std::optional<Transform>
FindTargetTransform(const Scene& scene, const Animator& animator, const std::string& name) {
   if (const auto fixed = animator.TargetTransforms.find(name); fixed != animator.TargetTransforms.end()) {
      return fixed->second;
   }
   const auto target = animator.Targets.find(name);
   if (target == animator.Targets.end() || target->second.Value == 0) {
      return std::nullopt;
   }
   const Entity entity = scene.FindEntity(target->second);
   if (entity.IsNull()) {
      return std::nullopt;
   }
   return scene.ComputeWorldTransform(entity);
}


// The target of the warp window named name (see "Motion warping" in AnimationSystem.h), as the
// root motion of the skeleton's entity should leave it: in the skeleton's model space as it
// stands now. Nothing if gameplay has set no target of that name.
//
// The target T is a world transform for the Animator's entity. The skeleton's entity hangs below
// it by S (the Transforms between them combined), so it should end at S then T, and relative to
// its world transform now, W, that is (S then T) then inverse(W).
std::optional<rtm::vqvf>
FindWarpTarget(const Scene& scene, const Animator& animator, const Entity animatorEntity, const Entity skeletonEntity, const std::string& name) {
   const auto target = animator.WarpTargets.find(name);
   if (target == animator.WarpTargets.end()) {
      return std::nullopt;
   }
   const Transform toAnimator = skeletonEntity == animatorEntity ? Transform{} : FindTransformToAncestor(scene, skeletonEntity, animatorEntity);
   const Transform world{.Translation = target->second.Translation, .Rotation = rtm::quat_normalize(target->second.Rotation)};
   const Transform model = RelativeTransform(CombineTransforms(toAnimator, world), scene.ComputeWorldTransform(skeletonEntity), Transform{});
   return rtm::vqv_set(model.Rotation, model.Translation, rtm::vector_set(1.0f));
}

}


AnimationSystem::AnimationSystem(AssetManager& assets, JobPool& jobs)
: m_Assets(assets)
, m_Jobs(jobs) {}


AssetHandle<SkeletonAsset>&
AnimationSystem::RequestSkeleton(const AssetId id) {
   const auto [slot, isNew] = m_Skeletons.try_emplace(id);
   if (isNew) {
      slot->second = m_Assets.Load<SkeletonAsset>(id);
   }
   return slot->second;
}


AssetHandle<ClipAsset>&
AnimationSystem::RequestClip(const AssetId id) {
   const auto [slot, isNew] = m_Clips.try_emplace(id);
   if (isNew) {
      slot->second = m_Assets.Load<ClipAsset>(id);
   }
   return slot->second;
}


AssetHandle<AnimationGraphAsset>&
AnimationSystem::RequestGraph(const AssetId id) {
   const auto [slot, isNew] = m_Graphs.try_emplace(id);
   if (isNew) {
      slot->second = m_Assets.Load<AnimationGraphAsset>(id);
   }
   return slot->second;
}


AssetHandle<BoneMaskAsset>&
AnimationSystem::RequestMask(const AssetId id) {
   const auto [slot, isNew] = m_Masks.try_emplace(id);
   if (isNew) {
      slot->second = m_Assets.Load<BoneMaskAsset>(id);
   }
   return slot->second;
}


AssetHandle<RagdollAsset>&
AnimationSystem::RequestJointLimits(const AssetId id) {
   const auto [slot, isNew] = m_JointLimitRagdolls.try_emplace(id);
   if (isNew) {
      slot->second = m_Assets.Load<RagdollAsset>(id);
   }
   return slot->second;
}


void
AnimationSystem::LoadAssets(const Scene& scene) {
   PKZL_PROFILE_FUNCTION();
   scene.Each<const SkeletonPose>([&](Entity, const SkeletonPose& pose) {
      if (!pose.Skeleton.IsNull()) {
         Wait(RequestSkeleton(pose.Skeleton));
      }
   });
   scene.Each<const Animator>([&](Entity, const Animator& animator) {
      if (!animator.Clip.IsNull()) {
         Wait(RequestClip(animator.Clip));
      }
      if (!animator.JointLimits.IsNull()) {
         Wait(RequestJointLimits(animator.JointLimits));
      }
      if (!animator.Graph.IsNull()) {
         AssetHandle<AnimationGraphAsset>& graph = RequestGraph(animator.Graph);
         Wait(graph);
         if (const AnimationGraphAsset* asset = graph.Get()) {
            // The graph's own clips, and the Animator's for its clip inputs. A clip input's
            // default that the Animator replaces is loaded too: it costs little, and it is what
            // plays if the Animator's clip is removed.
            for (const AssetId clip : asset->graph.GetClips()) {
               if (!clip.IsNull()) {
                  Wait(RequestClip(clip));
               }
            }
            for (const auto& [name, clip] : animator.ClipInputs) {
               if (!clip.IsNull() && asset->graph.FindClipInput(name)) {
                  Wait(RequestClip(clip));
               }
            }
            // The skeletons the graph and its masks name joints of, to find those joints on
            // characters of other rigs.
            for (const AssetId mask : asset->graph.GetMasks()) {
               AssetHandle<BoneMaskAsset>& maskHandle = RequestMask(mask);
               Wait(maskHandle);
               if (const BoneMaskAsset* maskAsset = maskHandle.Get(); maskAsset != nullptr && !maskAsset->skeleton.IsNull()) {
                  Wait(RequestSkeleton(maskAsset->skeleton));
               }
            }
            if (!asset->skeleton.IsNull()) {
               Wait(RequestSkeleton(asset->skeleton));
            }
         }
      }
   });
   // The skeletons clips were made for, to retarget those made for another skeleton than the one
   // they play on.
   std::vector<AssetId> clipSkeletons;
   for (const auto& [id, clip] : m_Clips) {
      if (const ClipAsset* asset = clip.Get()) {
         clipSkeletons.push_back(asset->skeleton);
      }
   }
   for (const AssetId skeleton : clipSkeletons) {
      if (!skeleton.IsNull()) {
         Wait(RequestSkeleton(skeleton));
      }
   }
}


void
AnimationSystem::InvalidateAssets(const std::span<const AssetId> ids) {
   for (const AssetId id : ids) {
      // Masks and IK chains are also resolved through the skeletons they were authored against,
      // which are not part of their keys, so a skeleton that changed resolves them all again: a
      // rare event, and cheap to recover from.
      if (m_Skeletons.contains(id)) {
         m_MaskWeights.clear();
         m_IKChains.clear();
      }
      m_Skeletons.erase(id);
      m_Clips.erase(id);
      m_Graphs.erase(id);
      m_Masks.erase(id);
      m_JointLimitRagdolls.erase(id);
      std::erase_if(m_JointLimits, [&](const auto& limits) {
         return limits.first.first == id || limits.first.second == id;
      });
      // A mask's weights depend on the mask and on the skeleton's joints, so a change to either
      // resolves them again, and likewise a graph's IK chains.
      std::erase_if(m_MaskWeights, [&](const auto& weights) {
         return weights.first.first == id || weights.first.second == id;
      });
      std::erase_if(m_IKChains, [&](const auto& chains) {
         return chains.first.first == id || chains.first.second == id;
      });
      // A retarget depends on both skeletons, and a retargeted clip on the clip and both.
      std::erase_if(m_Retargets, [&](const auto& retarget) {
         return retarget.first.first == id || retarget.first.second == id;
      });
      std::erase_if(m_RetargetedClips, [&](const auto& clip) {
         return clip.first.first == id || clip.first.second == id || clip.second.source == id;
      });
      std::erase_if(m_UnplayableClips, [&](const auto& clip) {
         return clip.first == id || clip.second == id;
      });
      // An instance of a graph that changed is made again once the new graph has loaded, and
      // carries over what it can from the old one, which is kept until then, with the graph it
      // plays.
      for (auto& [entity, player] : m_GraphPlayers) {
         if (player.graph.GetId() == id && player.instance != nullptr) {
            player.previousGraph = std::move(player.graph);
            player.previous = std::move(player.instance);
            player.graph = {};
         }
      }
   }
}


void
AnimationSystem::ReleaseAssets() {
   m_Skeletons.clear();
   m_Clips.clear();
   m_Graphs.clear();
   m_Masks.clear();
   m_MaskWeights.clear();
   m_IKChains.clear();
   m_JointLimitRagdolls.clear();
   m_JointLimits.clear();
   m_Retargets.clear();
   m_RetargetedClips.clear();
   m_GraphPlayers.clear();
   m_UnplayableClips.clear();
   m_AnimatorsWithoutSkeleton.clear();
}


const ClipAsset*
AnimationSystem::FindClip(const AssetId id) {
   return id.IsNull() ? nullptr : RequestClip(id).Get();
}


const SkeletonAsset*
AnimationSystem::FindSkeleton(const AssetId id) {
   return id.IsNull() ? nullptr : RequestSkeleton(id).Get();
}


AnimationGraphInstance*
AnimationSystem::FindGraphInstance(const Scene& scene, const Entity entity) {
   if (!scene.Has<Animator>(entity) || scene.Get<const Animator>(entity).Graph.IsNull()) {
      return nullptr;
   }
   const auto player = m_GraphPlayers.find(scene.Get<const Id>(entity));
   return player == m_GraphPlayers.end() ? nullptr : player->second.instance.get();
}


const Clip*
AnimationSystem::FindPlayableClip(const AssetId clipId, const AssetId skeletonId, const SkeletonAsset& skeleton) {
   const ClipAsset* clipAsset = FindClip(clipId);
   if (clipAsset == nullptr) {
      return nullptr;
   }
   const auto reportUnplayable = [&](const std::string& reason) {
      if (m_UnplayableClips.insert(std::pair(clipId, skeletonId)).second) {
         PKZL_CORE_LOG_WARN("Clip '{}' cannot be played on skeleton '{}': {}", clipAsset->name, skeleton.name, reason);
      }
   };
   if (clipAsset->skeleton == skeletonId) {
      // A clip and skeleton out of step, such as a clip compiled against an older skeleton.
      if (clipAsset->clip.GetJointCount() != skeleton.skeleton.GetJointCount()) {
         reportUnplayable(std::format("it has {} joints, and the skeleton {}", clipAsset->clip.GetJointCount(), skeleton.skeleton.GetJointCount()));
         return nullptr;
      }
      return &clipAsset->clip;
   }

   // Made for another skeleton: retargeted, once.
   const auto key = std::pair(clipId, skeletonId);
   if (const auto found = m_RetargetedClips.find(key); found != m_RetargetedClips.end()) {
      return &found->second.clip;
   }
   if (m_UnplayableClips.contains(key)) {
      return nullptr;
   }
   AssetHandle<SkeletonAsset>& sourceHandle = RequestSkeleton(clipAsset->skeleton);
   const SkeletonAsset* source = sourceHandle.Get();
   if (source == nullptr) {
      if (sourceHandle.IsFailed() || clipAsset->skeleton.IsNull()) {
         reportUnplayable("the skeleton it was made for, which it needs to be retargeted, did not load");
      }
      return nullptr;
   }
   if (clipAsset->clip.GetJointCount() != source->skeleton.GetJointCount()) {
      reportUnplayable(std::format("it has {} joints, and the skeleton '{}' it was made for {}", clipAsset->clip.GetJointCount(), source->name, source->skeleton.GetJointCount()));
      return nullptr;
   }
   const Retarget& retarget = FindRetarget(clipAsset->skeleton, *source, skeletonId, skeleton);
   if (!retarget.IsUsable()) {
      reportUnplayable(std::format("none of its joints are named like those of skeleton '{}', which it was made for", source->name));
      return nullptr;
   }
   RetargetedClip& retargeted = m_RetargetedClips[key];
   retargeted.source = clipAsset->skeleton;
   retargeted.clip = RetargetClip(clipAsset->clip, retarget, source->skeleton, skeleton.skeleton);
   return &retargeted.clip;
}


const Retarget&
AnimationSystem::FindRetarget(const AssetId sourceId, const SkeletonAsset& source, const AssetId targetId, const SkeletonAsset& target) {
   const auto key = std::pair(sourceId, targetId);
   if (const auto found = m_Retargets.find(key); found != m_Retargets.end()) {
      return found->second;
   }
   const Retarget& retarget = m_Retargets.emplace(key, Retarget(source.skeleton, target.skeleton)).first->second;
   if (!retarget.IsUsable()) {
      return retarget;
   }
   PKZL_CORE_LOG_INFO("Retargeting from skeleton '{}' to '{}': {} of its {} joints mapped, scaled by {:.3f}", source.name, target.name, retarget.GetMappedJointCount(), target.skeleton.GetJointCount(), retarget.GetScale());

   // How many joints are mapped says little, as rigs differ in fingers, twist joints and IK
   // controls that do not matter much. A joint of the body itself left unmapped does: it stands at
   // rest, and the character looks broken. Its source may be named in a way the joint map does not
   // know yet (see GetJointSynonyms in Animation/Retarget.cpp). A joint of a chain that is mapped
   // elsewhere along it (the middle of a spine of three, retargeted from one of two) is not, as
   // the chain as a whole follows the source.
   std::vector<std::string_view> unmapped;
   const std::vector<std::string> normalized = NormalizeJointNames(target.skeleton);
   std::set<std::string_view> mappedNames;
   for (std::size_t i = 0; i < normalized.size(); ++i) {
      if (retarget.GetSourceJoints()[i] != NoSourceJoint) {
         mappedNames.insert(normalized[i]);
      }
   }
   for (std::size_t i = 0; i < normalized.size(); ++i) {
      const std::string_view part = std::string_view(normalized[i]).substr(0, normalized[i].find(' '));
      const bool isBody = part == "hips" || part == "spine" || part == "neck" || part == "head" || part == "arm" || part == "hand" || part == "leg" || part == "foot";
      if (isBody && !normalized[i].ends_with(" tip") && !mappedNames.contains(normalized[i])) {
         unmapped.push_back(target.skeleton.GetJointNames()[i]);
      }
   }
   if (!unmapped.empty()) {
      PKZL_CORE_LOG_WARN("Retargeting from skeleton '{}' to '{}': {} of its body's joints, such as '{}', match none of the source's, and will not move", source.name, target.name, unmapped.size(), unmapped.front());
   }
   return retarget;
}


std::optional<ReferenceSkeleton>
AnimationSystem::FindReferenceSkeleton(const AssetId referenceId, const AssetId skeletonId, const SkeletonAsset& skeleton) {
   if (referenceId.IsNull() || referenceId == skeletonId) {
      return ReferenceSkeleton{};
   }
   AssetHandle<SkeletonAsset>& handle = RequestSkeleton(referenceId);
   const SkeletonAsset* reference = handle.Get();
   if (reference == nullptr) {
      // Without it, names are only found as they are, which is the best that can be done for a
      // reference that is missing; one still loading is waited for.
      return handle.GetStatus() == AssetStatus::Loading ? std::nullopt : std::optional(ReferenceSkeleton{});
   }
   return ReferenceSkeleton{.skeleton = &reference->skeleton, .retarget = &FindRetarget(referenceId, *reference, skeletonId, skeleton)};
}


std::span<const float>
AnimationSystem::FindMaskWeights(const AssetId maskId, const AssetId skeletonId, const SkeletonAsset& skeleton) {
   const auto key = std::pair(maskId, skeletonId);
   if (const auto found = m_MaskWeights.find(key); found != m_MaskWeights.end()) {
      return found->second;
   }
   const BoneMaskAsset* mask = RequestMask(maskId).Get();
   if (mask == nullptr) {
      return {};
   }
   const std::optional<ReferenceSkeleton> reference = FindReferenceSkeleton(mask->skeleton, skeletonId, skeleton);
   if (!reference) {
      return {};
   }
   std::vector<float>& weights = m_MaskWeights[key];
   weights.resize(skeleton.skeleton.GetJointCount());
   const std::vector<std::string> missing = ResolveBoneMask(mask->mask, skeleton.skeleton, weights, *reference);
   if (!missing.empty()) {
      PKZL_CORE_LOG_WARN("Bone mask '{}' names {} joint(s) that skeleton '{}' does not have, such as '{}'. They are left out.", mask->name, missing.size(), skeleton.name, missing.front());
   }
   return weights;
}


std::span<const ResolvedIKChain>
AnimationSystem::FindIKChains(const AssetId graphId, const AnimationGraphAsset& graph, const AssetId skeletonId, const SkeletonAsset& skeleton) {
   const auto key = std::pair(graphId, skeletonId);
   if (const auto found = m_IKChains.find(key); found != m_IKChains.end()) {
      return found->second;
   }
   const std::optional<ReferenceSkeleton> reference = FindReferenceSkeleton(graph.skeleton, skeletonId, skeleton);
   if (!reference) {
      return {};
   }
   std::vector<ResolvedIKChain>& chains = m_IKChains[key];
   chains = ResolveIKChains(graph.graph.GetIKs(), skeleton.skeleton, *reference);
   for (const ResolvedIKChain& chain : chains) {
      if (!chain.problem.empty()) {
         PKZL_CORE_LOG_WARN("An IK node of graph '{}' does nothing on skeleton '{}': {}", graph.name, skeleton.name, chain.problem);
      }
   }
   return chains;
}


std::span<const IKJointLimit>
AnimationSystem::FindJointLimits(const AssetId ragdollId, const AssetId skeletonId, const SkeletonAsset& skeleton) {
   const auto key = std::pair(ragdollId, skeletonId);
   if (const auto found = m_JointLimits.find(key); found != m_JointLimits.end()) {
      return found->second;
   }
   const RagdollAsset* ragdoll = RequestJointLimits(ragdollId).Get();
   if (ragdoll == nullptr) {
      return {};
   }
   std::vector<std::string> missing;
   std::vector<IKJointLimit>& limits = m_JointLimits[key];
   limits = MakeIKJointLimits(ragdoll->ragdoll, skeleton.skeleton, &missing);
   if (!missing.empty()) {
      PKZL_CORE_LOG_WARN("Ragdoll '{}' limits {} joint(s) that skeleton '{}' does not have, such as '{}'. IK leaves them out.", ragdoll->name, missing.size(), skeleton.name, missing.front());
   }
   return limits;
}


struct AnimationSystem::EvaluationScratch {
   // A character's joint-local pose, before it is taken to model space.
   std::vector<rtm::vqvf> localPose;
   // The events a clip passed, as indices into the clip's events.
   std::vector<uint32_t> crossedEvents;
   // The values of a graph's target inputs, in the skeleton's model space.
   std::vector<std::optional<rtm::vqvf>> targets;
};


bool
AnimationSystem::GatherClip(const Animator& animator, const AssetId skeletonId, const SkeletonAsset& skeleton, Character& character) {
   character.clip = FindPlayableClip(animator.Clip, skeletonId, skeleton);
   return character.clip != nullptr;
}


bool
AnimationSystem::GatherGraph(const Scene& scene, const Entity entity, const Animator& animator, const AssetId skeletonId, const SkeletonAsset& skeleton, Character& character) {
   GraphPlayer& player = m_GraphPlayers[scene.Get<const Id>(entity)];
   player.lastUpdate = m_UpdateCount;
   if (player.graph.GetId() != animator.Graph || player.instance == nullptr) {
      // Another graph was chosen, or this one is still loading: start it from the beginning once
      // it has loaded.
      player.graph = RequestGraph(animator.Graph);
      player.instance.reset();
      const AnimationGraphAsset* graph = player.graph.Get();
      if (graph == nullptr) {
         return false;
      }
      player.instance = std::make_unique<AnimationGraphInstance>(graph->graph);
      player.shownClips.assign(graph->graph.GetClips().size(), AssetId{});
      // The same graph, compiled again: carry on from where the old instance was, rather than
      // from the start.
      if (player.previous != nullptr && player.previousGraph.GetId() == animator.Graph) {
         player.instance->CarryOver(*player.previous);
      }
      player.previous.reset();
      player.previousGraph = {};
   }

   // Clip inputs are copied here rather than with the other inputs (see Evaluate), as which clips
   // the slots play decides which clips are looked up.
   const CompiledAnimationGraph& graph = player.instance->GetGraph();
   const std::span<const std::string> clipInputs = graph.GetClipInputs();
   const std::span<AssetId> clipInputValues = player.instance->GetClipInputValues();
   for (std::size_t i = 0; i < clipInputs.size(); ++i) {
      const auto clip = animator.ClipInputs.find(clipInputs[i]);
      clipInputValues[i] = clip != animator.ClipInputs.end() ? clip->second : graph.GetClips()[i];
   }

   // Clips are looked up afresh each update, rather than held by the instance, so that a clip
   // recompiled (and so reloaded) is picked up with nothing left pointing at the old one.
   //
   // A slot whose clip has changed (a clip input given another) moves to the new clip once it has
   // loaded, or failed to, and plays the one it showed before until then. A clip that loads in
   // the background takes a few frames, and a character dropping to its rest pose for those
   // frames, then snapping back, looks far worse than one carrying on a moment longer.
   const std::span<const AssetId> clips = player.instance->GetClips();
   player.clips.clear();
   for (std::size_t i = 0; i < clips.size(); ++i) {
      AssetId& shown = player.shownClips[i];
      if (clips[i] != shown && (clips[i].IsNull() || RequestClip(clips[i]).GetStatus() != AssetStatus::Loading || shown.IsNull())) {
         shown = clips[i];
      }
      player.clips.push_back(shown.IsNull() ? nullptr : FindPlayableClip(shown, skeletonId, skeleton));
   }
   player.masks.clear();
   for (const AssetId mask : graph.GetMasks()) {
      player.masks.push_back(FindMaskWeights(mask, skeletonId, skeleton));
   }
   character.player = &player;
   character.chains = graph.GetIKs().empty() ? std::span<const ResolvedIKChain>() : FindIKChains(player.graph.GetId(), *player.graph.Get(), skeletonId, skeleton);
   if (!graph.GetIKs().empty() && !animator.JointLimits.IsNull()) {
      character.jointLimits = FindJointLimits(animator.JointLimits, skeletonId, skeleton);
   }
   return true;
}


void
AnimationSystem::Evaluate(const Scene& scene, const Character& character, const float deltaTime, const bool willApplyRootMotion, EvaluationScratch& scratch) {
   Animator& animator = *character.animator;
   const Skeleton& skeleton = character.skeleton->skeleton;
   scratch.localPose.resize(skeleton.GetJointCount());
   const std::span<rtm::vqvf> localPose = scratch.localPose;

   if (character.clip != nullptr) {
      const Clip& clip = *character.clip;
      // The span starts where the time is now, so a time set directly (by scrubbing) since the
      // last update moves nothing and fires nothing.
      const float speed = animator.Speed * animator.PlaybackRate;
      const float startTime = ClampNormalizedTime(animator.Time);
      const PlaybackStep step = AdvancePlayback(animator.Time, clip.GetDuration(), deltaTime, speed, animator.IsLooping);
      const PlaybackSpan span{.startTime = startTime, .endTime = animator.Time, .loopCount = step.loopCount, .isBackwards = speed * deltaTime < 0.0f};

      animator.RootMotion = GetRootMotion(clip, span);
      if (!animator.WarpTargets.empty()) {
         if (const std::optional<uint32_t> window = FindWarpWindow(clip, span)) {
            const ClipWarpWindow& warp = clip.GetWarpWindows()[*window];
            if (const std::optional<rtm::vqvf> target = FindWarpTarget(scene, animator, character.entity, character.skeletonEntity, warp.name)) {
               animator.RootMotion = WarpRootMotion(clip, warp, span, animator.RootMotion, *target);
            }
         }
      }
      scratch.crossedEvents.clear();
      FindCrossedEvents(clip, span, scratch.crossedEvents);
      for (const uint32_t event : scratch.crossedEvents) {
         animator.Events.push_back({.name = clip.GetEvents()[event].name, .clip = animator.Clip});
      }

      SampleClip(clip, skeleton, animator.Time * clip.GetDuration(), localPose);
      SampleCurves(clip, animator.Time * clip.GetDuration(), animator.Curves);
      // An additive clip holds differences rather than a pose. Played on its own, it is shown
      // added to the rest pose, which is what a clip made additive against the rest pose was.
      if (clip.IsAdditive()) {
         ApplyAdditive(skeleton.GetRestPose(), localPose, 1.0f, {}, localPose);
      }
   } else {
      GraphPlayer& player = *character.player;
      AnimationGraphInstance& instance = *player.instance;

      // The Animator's inputs are the source of truth: each update, every graph input takes the
      // Animator's value for it, or the graph's default if the Animator has none. Inputs the
      // Animator names that the graph does not have (renamed, or removed) are ignored.
      const CompiledAnimationGraph& graph = instance.GetGraph();
      const std::span<const AnimationGraphInput> inputs = graph.GetInputs();
      const std::span<float> inputValues = instance.GetInputValues();
      for (std::size_t i = 0; i < inputs.size(); ++i) {
         // A trigger is on only in the update after it was fired, and is not a saved setting.
         if (inputs[i].type == AnimationValueType::Trigger) {
            inputValues[i] = std::ranges::contains(animator.Triggers, inputs[i].name) ? 1.0f : 0.0f;
            continue;
         }
         const auto value = animator.Inputs.find(inputs[i].name);
         inputValues[i] = value != animator.Inputs.end() ? value->second : inputs[i].defaultValue;
      }
      animator.Triggers.clear();
      const std::span<const AnimationVectorInput> vectorInputs = graph.GetVectorInputs();
      for (uint32_t i = 0; i < vectorInputs.size(); ++i) {
         const AnimationVectorInput& input = vectorInputs[i];
         std::array<float, 4> value = input.defaultValue;
         if (input.type == AnimationVectorType::Vector3) {
            if (const auto saved = animator.Vector3Inputs.find(input.name); saved != animator.Vector3Inputs.end()) {
               value = {rtm::vector_get_x(saved->second), rtm::vector_get_y(saved->second), rtm::vector_get_z(saved->second), 0.0f};
            }
         } else if (const auto saved = animator.QuaternionInputs.find(input.name); saved != animator.QuaternionInputs.end()) {
            const rtm::quatf rotation = rtm::quat_normalize(saved->second);
            value = {rtm::quat_get_x(rotation), rtm::quat_get_y(rotation), rtm::quat_get_z(rotation), rtm::quat_get_w(rotation)};
         }
         instance.SetVectorInput(i, value);
      }

      // The Animator's speed scales the graph's time, as it scales its clip's.
      const float graphSpeed = animator.Speed * animator.PlaybackRate;
      instance.Update(player.clips, deltaTime * graphSpeed);
      animator.RootMotion = instance.GetRootMotion();
      if (!animator.WarpTargets.empty()) {
         for (const AnimationGraphWarp& warp : instance.GetWarps()) {
            const Clip& clip = *player.clips[warp.clip];
            const ClipWarpWindow& window = clip.GetWarpWindows()[warp.window];
            if (const std::optional<rtm::vqvf> target = FindWarpTarget(scene, animator, character.entity, character.skeletonEntity, window.name)) {
               animator.RootMotion = WarpRootMotion(clip, window, warp.span, animator.RootMotion, *target, warp.isMirrored);
               break;
            }
         }
      }
      for (const AnimationGraphEvent& event : instance.GetEvents()) {
         if (event.kind == AnimationGraphEventKind::Clip) {
            animator.Events.push_back({.name = player.clips[event.clip]->GetEvents()[event.event].name, .clip = player.shownClips[event.clip]});
         } else {
            const AnimationEventKind kind = event.kind == AnimationGraphEventKind::StateEntered ? AnimationEventKind::StateEntered : AnimationEventKind::StateExited;
            // Back from the graph's time to the game's. Stopped, no time has passed in either.
            const float timeInState = graphSpeed != 0.0f ? event.timeInState / std::abs(graphSpeed) : 0.0f;
            animator.Events.push_back({.kind = kind, .name = graph.GetStateMachines()[event.stateMachine].states[event.state].name, .timeInState = timeInState});
         }
      }

      // Targets, now that the update's root motion is known (see "IK" in AnimationSystem.h). A
      // target's model space transform is its world transform relative to the skeleton entity's,
      // and, if root motion will move the character, relative to where it will move it to: the
      // skeleton entity's world transform W becomes M W, root motion M applied first, so a point p
      // in world space is at p W⁻¹ M⁻¹ in the skeleton's space then (row vectors, as everywhere).
      const std::span<const std::string> targetInputs = graph.GetTargetInputs();
      scratch.targets.assign(targetInputs.size(), std::nullopt);
      if (!targetInputs.empty()) {
         const Transform skeletonWorld = scene.ComputeWorldTransform(character.skeletonEntity);
         const Transform motion{.Translation = animator.RootMotion.translation, .Rotation = animator.RootMotion.rotation};
         const Transform inverseMotion = RelativeTransform(Transform{}, motion, Transform{});
         for (std::size_t i = 0; i < targetInputs.size(); ++i) {
            const std::optional<Transform> world = FindTargetTransform(scene, animator, targetInputs[i]);
            if (!world) {
               continue;
            }
            Transform model = RelativeTransform(*world, skeletonWorld, Transform{});
            if (willApplyRootMotion && animator.IsRootMotionApplied) {
               model = CombineTransforms(model, inverseMotion);
            }
            scratch.targets[i] = rtm::vqv_set(model.Rotation, model.Translation, model.Scale);
         }
      }

      instance.EvaluatePose(player.clips, skeleton, localPose, player.masks, {.chains = character.chains, .targets = scratch.targets, .jointLimits = character.jointLimits});
      const std::span<const CurveValue> curves = instance.GetCurves();
      animator.Curves.assign(curves.begin(), curves.end());
   }

   LocalToModel(skeleton, localPose, character.pose->ModelPose);
}


void
AnimationSystem::Update(Scene& scene, const float deltaTime, const bool willApplyRootMotion) {
   PKZL_PROFILE_FUNCTION();
   ++m_UpdateCount;
   // Every skeleton starts the update in its rest pose, and Animators play their clips over
   // it. A skeleton that nothing animates, because its Animator was removed or it never had
   // one, then stands at rest rather than frozen in whatever pose it was last given. Copying
   // the precomputed model space rest pose is cheap next to sampling a clip.
   scene.Each<SkeletonPose>([&](Entity, SkeletonPose& pose) {
      const SkeletonAsset* skeletonAsset = pose.Skeleton.IsNull() ? nullptr : RequestSkeleton(pose.Skeleton).Get();
      if (skeletonAsset == nullptr) {
         // No skeleton, or one still loading or that failed to: no pose.
         pose.ModelPose.clear();
         pose.PoseSkeleton = {};
         return;
      }
      // The vector keeps its memory from one update to the next, so this allocates only the
      // first time, or for a bigger skeleton.
      const std::span<const rtm::vqvf> restPose = skeletonAsset->skeleton.GetModelRestPose();
      pose.ModelPose.assign(restPose.begin(), restPose.end());
      pose.PoseSkeleton = pose.Skeleton;
   });

   // Gather: everything that touches the system's shared state, one Animator after another, in
   // scene order, so that problems are reported in the same order every time.
   {
      PKZL_PROFILE_SCOPE("Gather characters");
      m_Characters.clear();
      scene.Each<Animator>([&](const Entity entity, Animator& animator) {
         animator.RootMotion = rtm::vqv_identity();
         animator.Events.clear();
         animator.Curves.clear();

         const Entity skeletonEntity = FindAnimatedSkeleton(scene, entity);
         if (skeletonEntity.IsNull()) {
            if (const Id id = scene.Get<const Id>(entity); m_AnimatorsWithoutSkeleton.insert(id).second) {
               PKZL_CORE_LOG_WARN("Animator of entity {} has no skeleton to play: there is no SkeletonPose on its entity or below it", id);
            }
            return;
         }
         SkeletonPose& pose = scene.Get<SkeletonPose>(skeletonEntity);
         // Not loaded yet: the clip waits for it, rather than playing on unseen.
         if (pose.ModelPose.empty()) {
            return;
         }
         Character character{.animator = &animator, .entity = entity, .pose = &pose, .skeletonEntity = skeletonEntity, .skeleton = RequestSkeleton(pose.Skeleton).Get()};
         // With nothing to play yet, the skeleton stays at rest.
         const bool isPlaying = animator.Graph.IsNull() ? GatherClip(animator, pose.Skeleton, *character.skeleton, character) : GatherGraph(scene, entity, animator, pose.Skeleton, *character.skeleton, character);
         if (isPlaying) {
            m_Characters.push_back(character);
         }
      });
   }

   // Evaluate: characters are independent, so they are posed in parallel, each writing only its
   // own Animator, SkeletonPose and graph instance. No two characters share a SkeletonPose, as an
   // Animator never plays a skeleton another Animator plays (see FindAnimatedSkeleton). Each range
   // of characters makes its own scratch buffers.
   ParallelFor(m_Jobs, m_Characters.size(), s_CharactersPerRange, [&](const std::size_t begin, const std::size_t end) {
      PKZL_PROFILE_SCOPE("Evaluate characters");
      EvaluationScratch scratch;
      for (std::size_t i = begin; i < end; ++i) {
         Evaluate(scene, m_Characters[i], deltaTime, willApplyRootMotion, scratch);
      }
   });
   m_Characters.clear();

   // Instances no Animator played in this update belong to Animators, or entities, that are
   // gone, or that no longer play a graph.
   std::erase_if(m_GraphPlayers, [&](const auto& player) {
      return player.second.lastUpdate != m_UpdateCount;
   });

   ApplyJointOverrides(scene);
   UpdateSockets(scene);
}


// Each joint is overridden, or else keeps its animated transform relative to its parent: one
// forward pass in joint order, as LocalToModel makes, since a parent comes before its children. A
// joint is carried along only if its parent moved (was overridden, or carried along itself);
// the rest keep their model space transforms untouched, which is most of a skeleton when a
// script overrides a head or an arm.
void
AnimationSystem::ApplyJointOverrides(Scene& scene) {
   scene.Each<SkeletonPose>([&](Entity, SkeletonPose& pose) {
      if (pose.JointOverrides.empty() || pose.ModelPose.empty()) {
         // Nothing to apply, or the skeleton is loading: overrides wait for it.
         return;
      }
      if (pose.JointOverrides.size() != pose.ModelPose.size()) {
         // Written for another skeleton, before Skeleton changed: the joints no longer match.
         pose.JointOverrides.clear();
         return;
      }
      // ModelPose is not empty, so its skeleton has loaded.
      const Skeleton& skeleton = RequestSkeleton(pose.PoseSkeleton).Get()->skeleton;
      const std::span<const uint16_t> parents = skeleton.GetParents();
      m_AnimatedPose.assign(pose.ModelPose.begin(), pose.ModelPose.end());
      m_IsJointMoved.assign(pose.ModelPose.size(), 0);
      for (std::size_t i = 0; i < pose.ModelPose.size(); ++i) {
         if (const std::optional<rtm::vqvf>& joint = pose.JointOverrides[i]) {
            pose.ModelPose[i] = *joint;
            m_IsJointMoved[i] = 1;
         } else if (const uint16_t parent = parents[i]; parent != NoParent && m_IsJointMoved[parent]) {
            const Transform local = RelativeTransform(ToTransform(m_AnimatedPose[i]), ToTransform(m_AnimatedPose[parent]), ToTransform(m_AnimatedPose[i]));
            pose.ModelPose[i] = rtm::vqv_mul(ToVqv(local), pose.ModelPose[parent]);
            m_IsJointMoved[i] = 1;
         }
      }
   });
}


// Last, once every skeleton has its final pose for the update. The joint is found by name each
// time, which is a short search of the skeleton's names for each attached entity: cheap next to
// posing the skeleton, and nothing to go stale when the joint's name or the skeleton changes.
void
AnimationSystem::UpdateSockets(Scene& scene) {
   scene.Each<Socket>([&](const Entity entity, Socket& socket) {
      const Entity parent = scene.GetParent(entity);
      const SkeletonPose* pose = parent.IsNull() ? nullptr : scene.TryGet<SkeletonPose>(parent);
      if (pose == nullptr) {
         socket.JointTransform = {};
         if (const Id id = scene.Get<const Id>(entity); m_UnresolvedSockets.insert(id).second) {
            PKZL_CORE_LOG_WARN("Entity {} is attached to joint '{}', but its parent has no SkeletonPose, so it is placed as an ordinary child", id, socket.Joint);
         }
         return;
      }
      // Still loading: the entity stays where the joint last was.
      if (pose->ModelPose.empty()) {
         return;
      }
      const Skeleton& skeleton = RequestSkeleton(pose->PoseSkeleton).Get()->skeleton;
      const std::optional<uint16_t> joint = skeleton.FindJoint(socket.Joint);
      if (!joint) {
         socket.JointTransform = {};
         if (const Id id = scene.Get<const Id>(entity); m_UnresolvedSockets.insert(id).second) {
            PKZL_CORE_LOG_WARN("Entity {} is attached to joint '{}', which its parent's skeleton does not have, so it is placed as an ordinary child", id, socket.Joint);
         }
         return;
      }
      const rtm::vqvf& model = pose->ModelPose[*joint];
      socket.JointTransform = Transform{.Translation = model.translation, .Rotation = model.rotation, .Scale = model.scale};
   });
}


std::vector<IKDebugChain>
AnimationSystem::InspectIK(const Scene& scene, const Entity entity) const {
   std::vector<IKDebugChain> chains;
   if (!scene.Has<Animator>(entity) || scene.Get<const Animator>(entity).Graph.IsNull()) {
      return chains;
   }
   const auto player = m_GraphPlayers.find(scene.Get<const Id>(entity));
   const Entity skeletonEntity = FindAnimatedSkeleton(scene, entity);
   if (player == m_GraphPlayers.end() || player->second.instance == nullptr || skeletonEntity.IsNull()) {
      return chains;
   }
   const SkeletonPose& pose = scene.Get<const SkeletonPose>(skeletonEntity);
   const auto resolved = m_IKChains.find(std::pair(player->second.graph.GetId(), pose.PoseSkeleton));
   if (resolved == m_IKChains.end()) {
      return chains;
   }
   const rtm::matrix3x4f& toWorld = scene.Get<const WorldTransform>(skeletonEntity).Matrix;
   const auto toWorldPoint = [&](const std::array<float, 3>& point) {
      return rtm::matrix_mul_point3(rtm::vector_load3(point.data()), toWorld);
   };
   const std::span<const AnimationIKState> states = player->second.instance->GetIKStates();
   for (std::size_t i = 0; i < states.size() && i < resolved->second.size(); ++i) {
      if (states[i].status != IKNodeStatus::Solved) {
         continue;
      }
      IKDebugChain& chain = chains.emplace_back(IKDebugChain{.target = toWorldPoint(states[i].target), .isReached = states[i].isReached});
      for (const uint16_t joint : resolved->second[i].joints) {
         if (joint < pose.ModelPose.size()) {
            chain.joints.push_back(rtm::matrix_mul_point3(pose.ModelPose[joint].translation, toWorld));
         }
      }
      if (states[i].pole) {
         chain.pole = toWorldPoint(*states[i].pole);
      }
   }
   return chains;
}


// Root motion is measured in the skeleton's model space, the space of the entity the
// skeleton hangs from (its SkeletonPose's), and the Animator's entity is the one to move. Say R is the transform
// from the skeleton entity's space to the Animator entity's (the Transforms between them,
// combined), and M the motion. Applied to the skeleton entity's own Transform, M would move a
// point p of the skeleton to p M R in the Animator entity's space (row vectors, as everywhere
// in the engine). Moving the Animator's entity by M' instead takes it to p R M', so for the
// skeleton to end up in the same place,
//
//    R M' = M R,   so   M' = R^-1 M R
//
// That is M seen from the Animator entity's space: its translation turned and scaled by R,
// so that a skeleton authored in centimetres and lying on its back (a common glTF "Armature"
// node) moves the right distance the right way, and its rotation turned about the skeleton's
// origin, its feet, rather than about the Animator entity's. It is worked out afresh every
// update from the current Transforms, so it stays right whatever moves or turns the
// entities in between.
void
AnimationSystem::ApplyRootMotion(Scene& scene) const {
   PKZL_PROFILE_FUNCTION();
   scene.Each<const Animator>([&](const Entity entity, const Animator& animator) {
      // Most characters are not moving, and some are moved by something else: leave their
      // Transforms exactly as they are.
      if (!animator.IsRootMotionApplied || (rtm::vector_all_equal3(animator.RootMotion.translation, rtm::vector_zero()) && rtm::quat_get_w(animator.RootMotion.rotation) == 1.0f)) {
         return;
      }
      Transform motion{.Translation = animator.RootMotion.translation, .Rotation = animator.RootMotion.rotation};

      // The skeleton is the Animator's entity or one below it (see FindAnimatedSkeleton).
      const Entity skeletonEntity = FindAnimatedSkeleton(scene, entity);
      if (!skeletonEntity.IsNull() && skeletonEntity != entity) {
         const Transform toAnimator = FindTransformToAncestor(scene, skeletonEntity, entity);
         const Transform fromAnimator = RelativeTransform(Transform{}, toAnimator, Transform{});
         motion = CombineTransforms(CombineTransforms(fromAnimator, motion), toAnimator);
      }

      Transform& transform = scene.Get<Transform>(entity);
      transform = CombineTransforms(motion, transform);
      // Many small rotations multiplied together drift from unit length.
      transform.Rotation = rtm::quat_normalize(transform.Rotation);
   });
}

}
