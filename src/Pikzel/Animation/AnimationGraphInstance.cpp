#include "Pikzel/Animation/AnimationGraphInstance.h"
#include "Pikzel/Animation/Blend.h"
#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Playback.h"
#include "Pikzel/Animation/RootMotion.h"
#include "Pikzel/Animation/Skeleton.h"

#include <rtm/vqvf.h>

#include <algorithm>
#include <cassert>
#include <format>
#include <stdexcept>

namespace Pikzel {

namespace {

void CheckClipCount(const CompiledAnimationGraph& graph, const std::span<const Clip* const> clips) {
   if (clips.size() != graph.GetClips().size()) {
      throw std::invalid_argument(std::format("An animation graph of {} clip slots was given {} clips", graph.GetClips().size(), clips.size()));
   }
}

}


AnimationGraphInstance::AnimationGraphInstance(const CompiledAnimationGraph& graph)
: m_Graph(&graph)
, m_Clips(graph.GetClips().begin(), graph.GetClips().end())
, m_Times(graph.GetStateCount(), 0.0f)
, m_RootMotion(rtm::vqv_identity()) {
   m_Values.reserve(graph.GetValueCount());
   for (const AnimationGraphInput& input : graph.GetInputs()) {
      m_Values.push_back(input.defaultValue);
   }
   m_Values.insert(m_Values.end(), graph.GetConstants().begin(), graph.GetConstants().end());
}


const CompiledAnimationGraph& AnimationGraphInstance::GetGraph() const {
   return *m_Graph;
}


bool AnimationGraphInstance::SetInput(const std::string_view name, const float value) {
   const std::optional<uint32_t> slot = m_Graph->FindInput(name);
   if (!slot) {
      return false;
   }
   m_Values[*slot] = value;
   return true;
}


bool AnimationGraphInstance::SetInput(const std::string_view name, const bool value) {
   return SetInput(name, value ? 1.0f : 0.0f);
}


std::span<float> AnimationGraphInstance::GetInputValues() {
   return std::span(m_Values).first(m_Graph->GetInputs().size());
}


std::span<const float> AnimationGraphInstance::GetInputValues() const {
   return std::span(m_Values).first(m_Graph->GetInputs().size());
}


bool AnimationGraphInstance::SetClipInput(const std::string_view name, const AssetId clip) {
   const std::optional<uint32_t> slot = m_Graph->FindClipInput(name);
   if (!slot) {
      return false;
   }
   m_Clips[*slot] = clip;
   return true;
}


std::span<AssetId> AnimationGraphInstance::GetClipInputValues() {
   return std::span(m_Clips).first(m_Graph->GetClipInputs().size());
}


std::span<const AssetId> AnimationGraphInstance::GetClipInputValues() const {
   return std::span(m_Clips).first(m_Graph->GetClipInputs().size());
}


std::span<const AssetId> AnimationGraphInstance::GetClips() const {
   return m_Clips;
}


void AnimationGraphInstance::Update(const std::span<const Clip* const> clips, const float deltaTime) {
   CheckClipCount(*m_Graph, clips);
   m_Events.clear();
   m_RootMotion = m_Graph->GetRoot() == NoAnimationNode ? rtm::vqv_identity() : UpdateNode(m_Graph->GetRoot(), clips, deltaTime, nullptr);
}


void AnimationGraphInstance::EvaluatePose(const std::span<const Clip* const> clips, const Skeleton& skeleton, const std::span<rtm::vqvf> pose, const std::span<const std::span<const float>> masks) {
   CheckClipCount(*m_Graph, clips);
   if (pose.size() != skeleton.GetJointCount()) {
      throw std::invalid_argument(std::format("Evaluating an animation graph for a skeleton of {} joints into a pose of {}", skeleton.GetJointCount(), pose.size()));
   }
   if (masks.size() != m_Graph->GetMasks().size()) {
      throw std::invalid_argument(std::format("An animation graph of {} bone masks was given {}", m_Graph->GetMasks().size(), masks.size()));
   }
   for (const std::span<const float> mask : masks) {
      if (!mask.empty() && mask.size() != skeleton.GetJointCount()) {
         throw std::invalid_argument(std::format("A bone mask of {} weights was given for a skeleton of {} joints", mask.size(), skeleton.GetJointCount()));
      }
   }
   if (m_Graph->GetRoot() == NoAnimationNode) {
      std::ranges::copy(skeleton.GetRestPose(), pose.begin());
      return;
   }
   m_PoseBuffers.resize(static_cast<std::size_t>(m_Graph->GetPoseBufferCount()) * skeleton.GetJointCount());
   EvaluateNode(m_Graph->GetRoot(), clips, masks, skeleton, pose, 0);
}


const rtm::vqvf& AnimationGraphInstance::GetRootMotion() const {
   return m_RootMotion;
}


std::span<const AnimationGraphEvent> AnimationGraphInstance::GetEvents() const {
   return m_Events;
}


std::vector<AnimationNodeState> AnimationGraphInstance::InspectNodes() const {
   std::vector<AnimationNodeState> states(m_Graph->GetNodes().size());
   for (std::size_t i = 0; i < states.size(); ++i) {
      const AnimationGraphNode& node = m_Graph->GetNodes()[i];
      AnimationNodeState& state = states[i];
      if (node.kind == AnimationNodeKind::PlayClip) {
         state.time = ClampNormalizedTime(m_Times[node.state]);
      } else if (node.kind == AnimationNodeKind::SampleClip) {
         state.time = ClampNormalizedTime(m_Values[node.value]);
      } else if (node.kind == AnimationNodeKind::BlendSpace) {
         state.point = GetBlendSpacePoint(node);
         if (IsSynchronised(node)) {
            state.isSynchronised = true;
            state.time = ClampNormalizedTime(m_Times[node.state]);
         }
      } else {
         state.blendWeight = GetBlendWeight(node);
      }
   }
   // Nodes not reached from the root keep a weight of 0. The compiler leaves none out, but a
   // graph made by hand may hold them.
   if (m_Graph->GetRoot() != NoAnimationNode) {
      InspectNode(m_Graph->GetRoot(), 1.0f, states);
   }
   return states;
}


// Hands the node's share down to its inputs, skipping those UpdateNode and EvaluateNode skip.
void AnimationGraphInstance::InspectNode(const uint32_t index, const float weight, const std::span<AnimationNodeState> states) const {
   const AnimationGraphNode& node = m_Graph->GetNodes()[index];
   states[index].weight = weight;
   if (!TakesPoses(node.kind)) {
      return;
   }
   if (node.kind == AnimationNodeKind::BlendSpace) {
      for (const MixedInput& input : GetMixedInputs(node).Get()) {
         InspectNode(input.node, weight * input.weight, states);
      }
      return;
   }
   const float blendWeight = GetBlendWeight(node);
   InspectNode(node.inputs[0], weight, states);
   if (blendWeight > NegligibleBlendWeight) {
      InspectNode(node.inputs[1], weight * blendWeight, states);
   }
}


std::span<const AnimationGraphInstance::MixedInput> AnimationGraphInstance::MixedInputs::Get() const {
   return std::span(inputs).first(count);
}


// The weights come from where the point is among the samples (see BlendSpace.h), and those too
// small to see are dropped.
AnimationGraphInstance::MixedInputs AnimationGraphInstance::GetMixedInputs(const AnimationGraphNode& node) const {
   assert(node.kind == AnimationNodeKind::BlendSpace && "GetMixedInputs on a node that is not a Blend Space");
   MixedInputs mixed;
   const AnimationBlendSpace& blendSpace = m_Graph->GetBlendSpaces()[node.blendSpace];
   const std::array<float, 2> point = GetBlendSpacePoint(node);
   const BlendSpaceWeights weights = blendSpace.IsTwoDimensional() ? ComputeBlendSpaceWeights(blendSpace.points, blendSpace.triangulation, point) : ComputeBlendSpaceWeights(blendSpace.positions, point[0]);
   float total = 0.0f;
   for (const BlendSpaceWeight& weight : weights.Get()) {
      if (weight.weight > NegligibleBlendWeight) {
         mixed.inputs[mixed.count++] = {.node = blendSpace.inputs[weight.sample], .weight = weight.weight, .isSynchronised = blendSpace.IsSynchronised(weight.sample)};
         total += weight.weight;
      }
   }
   // The weights add up to 1, and there are at most three, so at least one is a third or more:
   // something is always left to scale up.
   assert(mixed.count > 0 && total > 0.0f);
   for (MixedInput& input : std::span(mixed.inputs).first(mixed.count)) {
      input.weight /= total;
   }
   return mixed;
}


std::array<float, 2> AnimationGraphInstance::GetBlendSpacePoint(const AnimationGraphNode& node) const {
   const AnimationBlendSpace& blendSpace = m_Graph->GetBlendSpaces()[node.blendSpace];
   return {m_Values[node.value], blendSpace.IsTwoDimensional() ? m_Values[blendSpace.y] : 0.0f};
}


float AnimationGraphInstance::GetBlendWeight(const AnimationGraphNode& node) const {
   // Written out rather than std::clamp, which would let a NaN through: here it becomes 0.
   const float weight = m_Values[node.value];
   return weight > 0.0f ? std::min(weight, 1.0f) : 0.0f;
}


bool AnimationGraphInstance::IsSynchronised(const AnimationGraphNode& node) const {
   return m_Values[node.sync] != 0.0f;
}


const Clip* AnimationGraphInstance::FindClip(const AnimationGraphNode& node, const std::span<const Clip* const> clips) {
   const Clip* clip = clips[node.clip];
   return clip != nullptr && clip->IsAdditive() == node.isAdditive ? clip : nullptr;
}


// A Blend Space follows its heaviest sample, rather than always its first, because it is the one
// that shows most: when synchronisation is turned on, every clip beneath jumps to the leader's
// time, and the leader itself does not move. Of two at the same weight the later leads, so that
// exactly halfway between two samples of a Blend Space 1D the higher one leads, as it does
// beyond. Then the next heaviest leads, and then, if none of those it mixes keeps time, any other
// of its samples. A sample left out of synchronisation never leads, as it would not share the
// time it led to: an idle among walks keeps its own, and the walks follow the heaviest walk.
std::optional<float> AnimationGraphInstance::GetLeaderTime(const uint32_t index) const {
   const AnimationGraphNode& node = m_Graph->GetNodes()[index];
   switch (node.kind) {
      case AnimationNodeKind::PlayClip:
         return m_Times[node.state];
      case AnimationNodeKind::BlendSpace: {
         MixedInputs mixed = GetMixedInputs(node);
         // Reversed, then sorted keeping the order of equals, so that of two at the same weight
         // the later comes first.
         const std::span<MixedInput> inputs = std::span(mixed.inputs).first(mixed.count);
         std::ranges::reverse(inputs);
         std::ranges::stable_sort(inputs, std::ranges::greater{}, &MixedInput::weight);
         for (const MixedInput& input : inputs) {
            if (!input.isSynchronised) {
               continue;
            }
            if (const std::optional<float> time = GetLeaderTime(input.node)) {
               return time;
            }
         }
         const AnimationBlendSpace& blendSpace = m_Graph->GetBlendSpaces()[node.blendSpace];
         for (uint32_t i = 0; i < blendSpace.inputs.size(); ++i) {
            if (!blendSpace.IsSynchronised(i)) {
               continue;
            }
            if (const std::optional<float> time = GetLeaderTime(blendSpace.inputs[i])) {
               return time;
            }
         }
         return std::nullopt;
      }
      case AnimationNodeKind::LayeredBlend:
      case AnimationNodeKind::Additive:
         return GetLeaderTime(node.inputs[0]);
      default:
         return std::nullopt;
   }
}


// Returns the root motion of the node's pose in this update. A Play Clip has its clip's: a Sample
// Clip's time is set rather than played, which moves nothing, as scrubbing moves nothing. A Blend
// Space blends its samples', keeping the character's speed (see BlendRootMotion).
//
// A Blend Space moves on the time of only the samples it uses. One at a negligible weight is left
// where it is, as if it were not in the graph, so a Play Clip blended out and back in carries on
// from where it was rather than from wherever it would have got to unseen. The events of every
// sample in use are reported, whatever their weights.
//
// A synchronised Blend Space with no synchronised Blend Space above it starts a sync group: it moves its own
// shared time on, at the rate GetRate gives, and hands the stretch it played down to everything
// beneath it. A Play Clip in the group plays that stretch instead of moving its own time: its
// time is set to the stretch's start, which, like scrubbing, moves nothing and fires nothing,
// and then played to its end. So a clip that was blended out, and kept its old time, rejoins the
// group in step with it rather than jumping and dragging the character along. A synchronised
// Blend Space inside a group is simply part of it: the outermost one keeps the time for all.
// A sample left out of synchronisation is updated as if no group were above it, so it keeps its
// own time, and a synchronised Blend Space beneath it starts a group of its own.
//
// Synchronisation can be turned on and off as the graph plays (by a Bool graph input). A Blend
// Space that does not start a group, being unsynchronised or inside another's group, keeps its shared
// time following the clip that leads its pose (GetLeaderTime), so that when it is turned on, the
// group starts from where the character visibly is: the leader carries on smoothly, and only the
// clips that were out of step with it jump. Turned off, each clip carries on from the group's
// time on its own.
//
// A Layered Blend or Additive has the root motion of its base, which shares any sync group it
// is in. Its second input is laid over the base rather than mixed with it, so it keeps time of
// its own (or of a sync group within it), and its root motion is not used. Its events are.
rtm::vqvf AnimationGraphInstance::UpdateNode(const uint32_t index, const std::span<const Clip* const> clips, const float deltaTime, const PlaybackSpan* sync) {
   const AnimationGraphNode& node = m_Graph->GetNodes()[index];
   if (node.kind == AnimationNodeKind::LayeredBlend || node.kind == AnimationNodeKind::Additive) {
      const rtm::vqvf rootMotion = UpdateNode(node.inputs[0], clips, deltaTime, sync);
      if (GetBlendWeight(node) > NegligibleBlendWeight) {
         UpdateNode(node.inputs[1], clips, deltaTime, nullptr);
      }
      return rootMotion;
   }
   if (node.kind == AnimationNodeKind::BlendSpace) {
      PlaybackSpan group;
      const bool isGroupStart = sync == nullptr && IsSynchronised(node);
      if (isGroupStart) {
         // The shared time is normalized, so it advances as a clip of one second played at the
         // group's rate would.
         float& time = m_Times[node.state];
         const float rate = GetRate(index, clips).value_or(0.0f);
         group.startTime = ClampNormalizedTime(time);
         const PlaybackStep step = AdvancePlayback(time, 1.0f, deltaTime, rate, node.isLooping);
         group.endTime = time;
         group.loopCount = step.loopCount;
         group.isBackwards = rate * deltaTime < 0.0f;
         sync = &group;
      }

      // Several steps of root motion are blended one after another, each into the blend of
      // those before it by its share of the weight so far: a, then b at wb / (wa + wb), then c
      // at wc / (wa + wb + wc). For two inputs that is exactly BlendRootMotion(a, b, wb).
      rtm::vqvf rootMotion = rtm::vqv_identity();
      float total = 0.0f;
      const MixedInputs mixed = GetMixedInputs(node);
      for (const MixedInput& input : mixed.Get()) {
         const rtm::vqvf motion = UpdateNode(input.node, clips, deltaTime, input.isSynchronised ? sync : nullptr);
         total += input.weight;
         rootMotion = &input == mixed.Get().data() ? motion : BlendRootMotion(rootMotion, motion, input.weight / total);
      }
      if (!isGroupStart) {
         if (const std::optional<float> leaderTime = GetLeaderTime(index)) {
            m_Times[node.state] = *leaderTime;
         }
      }
      return rootMotion;
   }

   const Clip* clip = FindClip(node, clips);
   if (node.kind != AnimationNodeKind::PlayClip || clip == nullptr) {
      return rtm::vqv_identity();
   }

   float& time = m_Times[node.state];
   if (sync != nullptr) {
      time = sync->endTime;
      return PlaySpan(node, *clip, *sync);
   }

   // As the AnimationSystem plays an Animator's clip (see AnimationSystem::Update).
   const float speed = m_Values[node.value];
   const float startTime = ClampNormalizedTime(time);
   const PlaybackStep step = AdvancePlayback(time, clip->GetDuration(), deltaTime, speed, node.isLooping);
   return PlaySpan(node, *clip, {.startTime = startTime, .endTime = time, .loopCount = step.loopCount, .isBackwards = speed * deltaTime < 0.0f});
}


// How fast the node's normalized time would go, in clip lengths per second, if it were played
// on its own: speed / duration for a Play Clip, so a two-second walk at speed 1 goes at 0.5 and
// a one-second run at 1. A Blend Space goes at its samples' rates blended by their weights,
// skipping a sample at a negligible weight as UpdateNode does, any sample left out of
// synchronisation, as it does not play at the shared time, and any sample with no rate, the
// others' weights then making up the whole. So near an unsynchronised idle, a walk at a tenth of
// the weight still sets the pace of its group, and steps at its own rate rather than the idle's. Nothing, for a node with no time to keep: a Sample
// Clip, a clip not loaded or of no length, or a Blend Space of only those. A Layered Blend or
// Additive goes at its base's rate, as only its base shares the group's time.
//
// The brief (docs/AnimationBrief.md) blends durations rather than rates, as Hazel did: a group
// of a 2 s walk and a 1 s run, half and half, lasts 1.5 s, a rate of 0.67, where blending rates
// gives 0.75. Both agree at weights 0 and 1, and neither is more correct in between, since
// neither knows how the character's stride really changes. Rates were chosen because they cope
// with every speed: a paused clip (speed 0) has a rate of 0 but an infinite duration, and one
// playing backwards a negative rate, which blends sensibly, where negative durations would not.
std::optional<float> AnimationGraphInstance::GetRate(const uint32_t index, const std::span<const Clip* const> clips) const {
   const AnimationGraphNode& node = m_Graph->GetNodes()[index];
   if (node.kind == AnimationNodeKind::BlendSpace) {
      float rate = 0.0f;
      float weight = 0.0f;
      for (const MixedInput& input : GetMixedInputs(node).Get()) {
         if (!input.isSynchronised) {
            continue;
         }
         if (const std::optional<float> inputRate = GetRate(input.node, clips)) {
            rate += input.weight * *inputRate;
            weight += input.weight;
         }
      }
      if (!(weight > 0.0f)) {
         return std::nullopt;
      }
      return rate / weight;
   }
   if (node.kind == AnimationNodeKind::LayeredBlend || node.kind == AnimationNodeKind::Additive) {
      return GetRate(node.inputs[0], clips);
   }
   const Clip* clip = FindClip(node, clips);
   if (node.kind != AnimationNodeKind::PlayClip || clip == nullptr || !(clip->GetDuration() > 0.0f)) {
      return std::nullopt;
   }
   return m_Values[node.value] / clip->GetDuration();
}


rtm::vqvf AnimationGraphInstance::PlaySpan(const AnimationGraphNode& node, const Clip& clip, const PlaybackSpan& span) {
   m_CrossedEvents.clear();
   FindCrossedEvents(clip, span, m_CrossedEvents);
   for (const uint32_t event : m_CrossedEvents) {
      m_Events.push_back({.clip = node.clip, .event = event});
   }
   // Qualified, as the member GetRootMotion would otherwise hide the free function.
   return Pikzel::GetRootMotion(clip, span);
}


// Writes the node's pose into pose. A node that takes poses evaluates its inputs depth first:
// the first into pose itself, then the second into pose buffer poseBuffer, after which the two
// are combined into pose. The second input's own inputs use the buffers after poseBuffer, while
// the first's, which are done with by the time the second starts, can use poseBuffer itself.
// So the buffers are a stack, as deep as such nodes are nested in second inputs, and the
// compiled graph has counted how deep that is (GetPoseBufferCount). A Blend Space's third
// input, if it mixes one, reuses the second's buffer once the second has been blended in.
void AnimationGraphInstance::EvaluateNode(const uint32_t index, const std::span<const Clip* const> clips, const std::span<const std::span<const float>> masks, const Skeleton& skeleton, const std::span<rtm::vqvf> pose, const uint32_t poseBuffer) {
   const AnimationGraphNode& node = m_Graph->GetNodes()[index];
   if (node.kind == AnimationNodeKind::LayeredBlend || node.kind == AnimationNodeKind::Additive) {
      EvaluateNode(node.inputs[0], clips, masks, skeleton, pose, poseBuffer);
      // The same choice as UpdateNode makes. A mask that cannot be used leaves the layer out.
      const float weight = GetBlendWeight(node);
      const std::span<const float> mask = node.mask == NoBoneMask ? std::span<const float>() : masks[node.mask];
      if (weight <= NegligibleBlendWeight || (node.mask != NoBoneMask && mask.empty())) {
         return;
      }
      const std::span<rtm::vqvf> over = std::span(m_PoseBuffers).subspan(static_cast<std::size_t>(poseBuffer) * pose.size(), pose.size());
      EvaluateNode(node.inputs[1], clips, masks, skeleton, over, poseBuffer + 1);
      if (node.kind == AnimationNodeKind::LayeredBlend) {
         BlendPoses(pose, over, weight, mask, pose);
      } else {
         ApplyAdditive(pose, over, weight, mask, pose);
      }
      return;
   }
   if (node.kind == AnimationNodeKind::BlendSpace) {
      // The same choice of inputs as UpdateNode makes, so that an input whose time did not move
      // is not sampled either, and blended one after another as its root motion is. With three
      // inputs this is not quite a weighted average of their rotations, since the first blend's
      // rotations are normalised before the second, but the difference is far too small to see
      // at the angles poses are blended across, as for nlerp itself (see Blend.h).
      const std::span<rtm::vqvf> buffer = std::span(m_PoseBuffers).subspan(static_cast<std::size_t>(poseBuffer) * pose.size(), pose.size());
      float total = 0.0f;
      const MixedInputs mixed = GetMixedInputs(node);
      for (const MixedInput& input : mixed.Get()) {
         total += input.weight;
         if (&input == mixed.Get().data()) {
            EvaluateNode(input.node, clips, masks, skeleton, pose, poseBuffer);
         } else {
            EvaluateNode(input.node, clips, masks, skeleton, buffer, poseBuffer + 1);
            BlendPoses(pose, buffer, input.weight / total, pose);
         }
      }
      return;
   }

   const Clip* clip = FindClip(node, clips);
   if (clip == nullptr) {
      if (node.isAdditive) {
         std::ranges::fill(pose, rtm::vqv_identity());
      } else {
         std::ranges::copy(skeleton.GetRestPose(), pose.begin());
      }
      return;
   }
   const float time = node.kind == AnimationNodeKind::PlayClip ? m_Times[node.state] : m_Values[node.value];
   SampleClip(*clip, skeleton, ClampNormalizedTime(time) * clip->GetDuration(), pose);
}

}
