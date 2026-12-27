#include "Pikzel/Animation/AnimationGraphInstance.h"
#include "Pikzel/Animation/Blend.h"
#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Mirror.h"
#include "Pikzel/Animation/MotionWarping.h"
#include "Pikzel/Animation/Playback.h"
#include "Pikzel/Animation/RootMotion.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Core/Assert.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <stdexcept>
#include <utility>

namespace Pikzel {

namespace {

void
CheckClipCount(const CompiledAnimationGraph& graph, const std::span<const Clip* const> clips) {
   if (clips.size() != graph.GetClips().size()) {
      throw std::invalid_argument(std::format("An animation graph of {} clip slots was given {} clips", graph.GetClips().size(), clips.size()));
   }
}


// Root motion made to cover scale times the time it covered, by scaling its distance and its
// angle of turn: the same speed and rate of turn over a step of another length.
rtm::vqvf
ScaleRootMotion(const rtm::vqvf& motion, const float scale) {
   rtm::vector4f axis;
   float angle = 0.0f;
   rtm::quat_to_axis_angle(motion.rotation, axis, angle);
   return rtm::vqv_set(rtm::quat_from_axis_angle(axis, angle * scale), rtm::vector_mul(motion.translation, scale), rtm::vector_set(1.0f));
}

}


AnimationGraphInstance::AnimationGraphInstance(const CompiledAnimationGraph& graph)
: m_Graph(&graph)
, m_IsTargetSet(graph.GetTargetTransforms().size(), false)
, m_Clips(graph.GetClips().begin(), graph.GetClips().end())
, m_Times(graph.GetStateCount(), 0.0f)
, m_Machines(graph.GetStateMachines().size())
, m_MachinePoses(graph.GetStateMachines().size())
, m_OneShots(graph.GetOneShots().size())
, m_CurveBuffers(graph.GetPoseBufferCount())
, m_IKStates(graph.GetIKs().size())
, m_RootMotion(rtm::vqv_identity()) {
   m_Values.reserve(graph.GetValueCount());
   for (const AnimationGraphInput& input : graph.GetInputs()) {
      m_Values.push_back(input.defaultValue);
   }
   for (const AnimationVectorInput& input : graph.GetVectorInputs()) {
      m_Values.insert(m_Values.end(), input.defaultValue.begin(), input.defaultValue.begin() + input.GetSlotCount());
   }
   m_Values.insert(m_Values.end(), graph.GetConstants().begin(), graph.GetConstants().end());
   // After the values, which the Entry nodes' choices test.
   for (std::size_t i = 0; i < m_Machines.size(); ++i) {
      m_Machines[i].current = ChooseEntry(graph.GetStateMachines()[i]);
   }
   m_IsMachineInertialized.reserve(m_Machines.size());
   for (const AnimationStateMachine& machine : graph.GetStateMachines()) {
      m_IsMachineInertialized.push_back(std::ranges::any_of(machine.transitions, [](const AnimationStateTransition& transition) {
         return transition.blend == TransitionBlend::Inertialize && transition.target != ExitStateTarget;
      }));
   }
}


const CompiledAnimationGraph&
AnimationGraphInstance::GetGraph() const {
   return *m_Graph;
}


bool
AnimationGraphInstance::SetInput(const std::string_view name, const float value) {
   const std::optional<uint32_t> slot = m_Graph->FindInput(name);
   if (!slot) {
      return false;
   }
   m_Values[*slot] = value;
   return true;
}


bool
AnimationGraphInstance::SetInput(const std::string_view name, const bool value) {
   return SetInput(name, value ? 1.0f : 0.0f);
}


std::span<float>
AnimationGraphInstance::GetInputValues() {
   return std::span(m_Values).first(m_Graph->GetInputs().size());
}


std::span<const float>
AnimationGraphInstance::GetInputValues() const {
   return std::span(m_Values).first(m_Graph->GetInputs().size());
}


bool
AnimationGraphInstance::SetVector3Input(const std::string_view name, const rtm::vector4f& value) {
   const std::optional<uint32_t> index = m_Graph->FindVectorInput(name);
   if (!index || m_Graph->GetVectorInputs()[*index].type != AnimationVectorType::Vector3) {
      return false;
   }
   SetVectorInput(*index, {rtm::vector_get_x(value), rtm::vector_get_y(value), rtm::vector_get_z(value), 0.0f});
   return true;
}


bool
AnimationGraphInstance::SetQuaternionInput(const std::string_view name, const rtm::quatf& value) {
   const std::optional<uint32_t> index = m_Graph->FindVectorInput(name);
   if (!index || m_Graph->GetVectorInputs()[*index].type != AnimationVectorType::Quaternion) {
      return false;
   }
   SetVectorInput(*index, {rtm::quat_get_x(value), rtm::quat_get_y(value), rtm::quat_get_z(value), rtm::quat_get_w(value)});
   return true;
}


void
AnimationGraphInstance::SetVectorInput(const uint32_t index, const std::array<float, 4>& value) {
   const AnimationVectorInput& input = m_Graph->GetVectorInputs()[index];
   std::copy_n(value.begin(), input.GetSlotCount(), m_Values.begin() + input.slot);
}


std::array<float, 4>
AnimationGraphInstance::GetVectorInput(const uint32_t index) const {
   const AnimationVectorInput& input = m_Graph->GetVectorInputs()[index];
   std::array<float, 4> value = {};
   std::copy_n(m_Values.begin() + input.slot, input.GetSlotCount(), value.begin());
   return value;
}


bool
AnimationGraphInstance::SetClipInput(const std::string_view name, const AssetId clip) {
   const std::optional<uint32_t> slot = m_Graph->FindClipInput(name);
   if (!slot) {
      return false;
   }
   m_Clips[*slot] = clip;
   return true;
}


std::span<AssetId>
AnimationGraphInstance::GetClipInputValues() {
   return std::span(m_Clips).first(m_Graph->GetClipInputs().size());
}


std::span<const AssetId>
AnimationGraphInstance::GetClipInputValues() const {
   return std::span(m_Clips).first(m_Graph->GetClipInputs().size());
}


std::span<const AssetId>
AnimationGraphInstance::GetClips() const {
   return m_Clips;
}


void
AnimationGraphInstance::Update(const std::span<const Clip* const> clips, const float deltaTime) {
   CheckClipCount(*m_Graph, clips);
   ++m_UpdateCount;
   m_Events.clear();
   m_Warps.clear();
   WriteCurveSlots(NoAnimationNode, m_Curves);
   m_IsRootMotionUsed = true;
   m_RootMotion = m_Graph->GetRoot() == NoAnimationNode ? rtm::vqv_identity() : UpdateNode(m_Graph->GetRoot(), clips, deltaTime, nullptr);
   const std::span<const AnimationGraphInput> inputs = m_Graph->GetInputs();
   for (std::size_t i = 0; i < inputs.size(); ++i) {
      if (inputs[i].type == AnimationValueType::Trigger) {
         m_Values[i] = 0.0f;
      }
   }
}


void
AnimationGraphInstance::EvaluatePose(const std::span<const Clip* const> clips, const Skeleton& skeleton, const std::span<rtm::vqvf> pose, const std::span<const std::span<const float>> masks, const AnimationIKInputs& ik) {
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
   if (!ik.chains.empty() && ik.chains.size() != m_Graph->GetIKs().size()) {
      throw std::invalid_argument(std::format("An animation graph of {} IK nodes was given {} chains", m_Graph->GetIKs().size(), ik.chains.size()));
   }
   if (!ik.targets.empty() && ik.targets.size() != m_Graph->GetTargetInputs().size()) {
      throw std::invalid_argument(std::format("An animation graph of {} target inputs was given {} targets", m_Graph->GetTargetInputs().size(), ik.targets.size()));
   }
   if (!ik.jointLimits.empty() && ik.jointLimits.size() != skeleton.GetJointCount()) {
      throw std::invalid_argument(std::format("A skeleton of {} joints was given {} joint limits", skeleton.GetJointCount(), ik.jointLimits.size()));
   }
   // Each Target Transform's outputs take its target's position and rotation, while it has one.
   const std::span<const AnimationTargetTransform> targetTransforms = m_Graph->GetTargetTransforms();
   for (std::size_t i = 0; i < targetTransforms.size(); ++i) {
      const AnimationTargetTransform& transform = targetTransforms[i];
      const std::optional<rtm::vqvf> target = ik.targets.empty() ? std::nullopt : ik.targets[transform.target];
      m_IsTargetSet[i] = target.has_value();
      if (target) {
         rtm::vector_store3(target->translation, &m_Values[transform.position]);
         rtm::quat_store(target->rotation, &m_Values[transform.rotation]);
      }
   }
   // An IK node the evaluation does not reach (in a state not playing, say) did nothing this time.
   std::ranges::fill(m_IKStates, AnimationIKState{});
   if (m_Graph->GetRoot() == NoAnimationNode) {
      std::ranges::copy(skeleton.GetRestPose(), pose.begin());
      m_Curves.clear();
      return;
   }
   m_PoseBuffers.resize(static_cast<std::size_t>(m_Graph->GetPoseBufferCount()) * skeleton.GetJointCount());
   m_MirrorScratch.resize(2 * static_cast<std::size_t>(skeleton.GetJointCount()));
   EvaluateNode(m_Graph->GetRoot(), clips, masks, ik, skeleton, pose, 0);
   EvaluateCurves(m_Graph->GetRoot(), clips, m_Curves);
}


std::span<const CurveValue>
AnimationGraphInstance::GetCurves() const {
   return m_Curves;
}


const rtm::vqvf&
AnimationGraphInstance::GetRootMotion() const {
   return m_RootMotion;
}


std::span<const AnimationGraphEvent>
AnimationGraphInstance::GetEvents() const {
   return m_Events;
}


std::span<const AnimationGraphWarp>
AnimationGraphInstance::GetWarps() const {
   return m_Warps;
}


std::span<const AnimationIKState>
AnimationGraphInstance::GetIKStates() const {
   return m_IKStates;
}


std::vector<AnimationNodeState>
AnimationGraphInstance::InspectNodes() const {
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
      } else if (node.kind == AnimationNodeKind::StateMachine) {
         const MachineState& machine = m_Machines[node.stateMachine];
         state.currentState = machine.current;
         state.isFinished = machine.isFinished;
         if (machine.transition) {
            state.nextState = m_Graph->GetStateMachines()[node.stateMachine].transitions[*machine.transition].target;
            state.transition = machine.transition;
            state.transitionProgress = GetTransitionWeight(node);
            state.isFromHeldPose = machine.isFromHeldPose;
         }
         if (machine.inertialization) {
            const float duration = m_Graph->GetStateMachines()[node.stateMachine].transitions[*machine.inertialization].duration;
            state.inertialization = machine.inertialization;
            state.inertializationProgress = duration > 0.0f ? std::min(machine.inertializationElapsed / duration, 1.0f) : 1.0f;
         }
      } else {
         state.blendWeight = node.kind == AnimationNodeKind::IK ? GetBlendWeight(node) : GetOverlayWeight(node);
         if (node.kind == AnimationNodeKind::IK) {
            state.ik = m_IKStates[node.ik];
         }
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
void
AnimationGraphInstance::InspectNode(const uint32_t index, const float weight, const std::span<AnimationNodeState> states) const {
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
   if (node.kind == AnimationNodeKind::StateMachine) {
      const AnimationStateMachine& machine = m_Graph->GetStateMachines()[node.stateMachine];
      const MachineState& state = m_Machines[node.stateMachine];
      const float progress = GetTransitionWeight(node);
      // A held pose is no node's: the current state is not played.
      if (progress < 1.0f - NegligibleBlendWeight && !state.isFromHeldPose) {
         InspectNode(machine.states[state.current].node, weight * (1.0f - progress), states);
      }
      if (state.transition && progress > NegligibleBlendWeight) {
         InspectNode(machine.states[machine.transitions[*state.transition].target].node, weight * progress, states);
      }
      return;
   }
   // An IK node corrects its input, which shows at every weight.
   if (node.kind == AnimationNodeKind::IK) {
      InspectNode(node.inputs[0], weight, states);
      return;
   }
   const float blendWeight = GetOverlayWeight(node);
   InspectNode(node.inputs[0], weight, states);
   if (blendWeight > NegligibleBlendWeight) {
      InspectNode(node.inputs[1], weight * blendWeight, states);
   }
}


std::span<const AnimationGraphInstance::MixedInput>
AnimationGraphInstance::MixedInputs::Get() const {
   return std::span(inputs).first(count);
}


// The weights come from where the point is among the samples (see BlendSpace.h), and those too
// small to see are dropped.
AnimationGraphInstance::MixedInputs
AnimationGraphInstance::GetMixedInputs(const AnimationGraphNode& node) const {
   PKZL_CORE_ASSERT(node.kind == AnimationNodeKind::BlendSpace, "GetMixedInputs on a node that is not a Blend Space");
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
   PKZL_CORE_ASSERT(mixed.count > 0 && total > 0.0f);
   for (MixedInput& input : std::span(mixed.inputs).first(mixed.count)) {
      input.weight /= total;
   }
   return mixed;
}


std::array<float, 2>
AnimationGraphInstance::GetBlendSpacePoint(const AnimationGraphNode& node) const {
   const AnimationBlendSpace& blendSpace = m_Graph->GetBlendSpaces()[node.blendSpace];
   return {m_Values[node.value], blendSpace.IsTwoDimensional() ? m_Values[blendSpace.y] : 0.0f};
}


float
AnimationGraphInstance::GetBlendWeight(const AnimationGraphNode& node) const {
   // Written out rather than std::clamp, which would let a NaN through: here it becomes 0.
   const float weight = m_Values[node.value];
   return weight > 0.0f ? std::min(weight, 1.0f) : 0.0f;
}


float
AnimationGraphInstance::GetOverlayWeight(const AnimationGraphNode& node) const {
   return node.kind == AnimationNodeKind::OneShot ? m_OneShots[node.oneShot].weight : GetBlendWeight(node);
}


bool
AnimationGraphInstance::IsSynchronised(const AnimationGraphNode& node) const {
   return m_Values[node.sync] != 0.0f;
}


const Clip*
AnimationGraphInstance::FindClip(const AnimationGraphNode& node, const std::span<const Clip* const> clips) {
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
std::optional<float>
AnimationGraphInstance::GetLeaderTime(const uint32_t index) const {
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
      case AnimationNodeKind::OneShot:
      case AnimationNodeKind::IK:
         return GetLeaderTime(node.inputs[0]);
      case AnimationNodeKind::StateMachine: {
         // The state it is going to, in a transition, as that is where it is heading.
         const AnimationStateMachine& machine = m_Graph->GetStateMachines()[node.stateMachine];
         const MachineState& state = m_Machines[node.stateMachine];
         const uint32_t leader = state.transition ? machine.transitions[*state.transition].target : state.current;
         return GetLeaderTime(machine.states[leader].node);
      }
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
// its own (or of a sync group within it), and its root motion is not used. Its events are. A One
// Shot is the same, except that its action plays only while the shot does (see UpdateOneShot).
rtm::vqvf
AnimationGraphInstance::UpdateNode(const uint32_t index, const std::span<const Clip* const> clips, const float deltaTime, const PlaybackSpan* sync) {
   const AnimationGraphNode& node = m_Graph->GetNodes()[index];
   if (node.kind == AnimationNodeKind::StateMachine) {
      // A state machine keeps time of its own: no sync group above reaches into it.
      return UpdateStateMachine(node, clips, deltaTime);
   }
   if (node.kind == AnimationNodeKind::IK) {
      // No time of its own: its input plays as if it were not there.
      return UpdateNode(node.inputs[0], clips, deltaTime, sync);
   }
   if (node.kind == AnimationNodeKind::LayeredBlend || node.kind == AnimationNodeKind::Additive) {
      const rtm::vqvf rootMotion = UpdateNode(node.inputs[0], clips, deltaTime, sync);
      ReadPoseCurves(node.inputs[0], clips);
      if (GetBlendWeight(node) > NegligibleBlendWeight) {
         const bool wasRootMotionUsed = std::exchange(m_IsRootMotionUsed, false);
         UpdateNode(node.inputs[1], clips, deltaTime, nullptr);
         m_IsRootMotionUsed = wasRootMotionUsed;
      }
      return rootMotion;
   }
   if (node.kind == AnimationNodeKind::OneShot) {
      const rtm::vqvf rootMotion = UpdateNode(node.inputs[0], clips, deltaTime, sync);
      const bool wasRootMotionUsed = std::exchange(m_IsRootMotionUsed, false);
      UpdateOneShot(node, clips, deltaTime);
      m_IsRootMotionUsed = wasRootMotionUsed;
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
// The brief (docs/AnimationBrief.md) blends durations rather than rates: a group
// of a 2 s walk and a 1 s run, half and half, lasts 1.5 s, a rate of 0.67, where blending rates
// gives 0.75. Both agree at weights 0 and 1, and neither is more correct in between, since
// neither knows how the character's stride really changes. Rates were chosen because they cope
// with every speed: a paused clip (speed 0) has a rate of 0 but an infinite duration, and one
// playing backwards a negative rate, which blends sensibly, where negative durations would not.
std::optional<float>
AnimationGraphInstance::GetRate(const uint32_t index, const std::span<const Clip* const> clips) const {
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
   if (node.kind == AnimationNodeKind::LayeredBlend || node.kind == AnimationNodeKind::Additive || node.kind == AnimationNodeKind::OneShot || node.kind == AnimationNodeKind::IK) {
      return GetRate(node.inputs[0], clips);
   }
   if (node.kind == AnimationNodeKind::StateMachine) {
      // It keeps its own time (see UpdateNode), so it adds nothing to a sync group's rate.
      return std::nullopt;
   }
   const Clip* clip = FindClip(node, clips);
   if (node.kind != AnimationNodeKind::PlayClip || clip == nullptr || !(clip->GetDuration() > 0.0f)) {
      return std::nullopt;
   }
   return m_Values[node.value] / clip->GetDuration();
}


rtm::vqvf
AnimationGraphInstance::PlaySpan(const AnimationGraphNode& node, const Clip& clip, const PlaybackSpan& span) {
   m_CrossedEvents.clear();
   FindCrossedEvents(clip, span, m_CrossedEvents);
   for (const uint32_t event : m_CrossedEvents) {
      m_Events.push_back({.clip = node.clip, .event = event});
   }
   const bool isMirrored = IsMirrored(node);
   if (m_IsRootMotionUsed) {
      if (const std::optional<uint32_t> window = FindWarpWindow(clip, span)) {
         m_Warps.push_back({.clip = node.clip, .window = *window, .span = span, .isMirrored = isMirrored});
      }
   }
   // Qualified, as the member GetRootMotion would otherwise hide the free function.
   const rtm::vqvf motion = Pikzel::GetRootMotion(clip, span);
   return isMirrored ? MirrorTransform(motion) : motion;
}


// Writes the node's pose into pose. A node that takes poses evaluates its inputs depth first:
// the first into pose itself, then the second into pose buffer poseBuffer, after which the two
// are combined into pose. The second input's own inputs use the buffers after poseBuffer, while
// the first's, which are done with by the time the second starts, can use poseBuffer itself.
// So the buffers are a stack, as deep as such nodes are nested in second inputs, and the
// compiled graph has counted how deep that is (GetPoseBufferCount). A Blend Space's third
// input, if it mixes one, reuses the second's buffer once the second has been blended in.
void
AnimationGraphInstance::EvaluateNode(const uint32_t index, const std::span<const Clip* const> clips, const std::span<const std::span<const float>> masks, const AnimationIKInputs& ik, const Skeleton& skeleton, const std::span<rtm::vqvf> pose, const uint32_t poseBuffer) {
   const AnimationGraphNode& node = m_Graph->GetNodes()[index];
   if (node.kind == AnimationNodeKind::IK) {
      EvaluateNode(node.inputs[0], clips, masks, ik, skeleton, pose, poseBuffer);
      ReadPoseCurves(node.inputs[0], clips);
      ApplyIKNode(node, ik, skeleton, pose);
      return;
   }
   if (node.kind == AnimationNodeKind::LayeredBlend || node.kind == AnimationNodeKind::Additive || node.kind == AnimationNodeKind::OneShot) {
      EvaluateNode(node.inputs[0], clips, masks, ik, skeleton, pose, poseBuffer);
      // The same choice as UpdateNode makes. A mask that cannot be used leaves the layer out.
      const float weight = GetOverlayWeight(node);
      const std::span<const float> mask = node.mask == NoBoneMask ? std::span<const float>() : masks[node.mask];
      if (weight <= NegligibleBlendWeight || (node.mask != NoBoneMask && mask.empty())) {
         return;
      }
      const std::span<rtm::vqvf> over = std::span(m_PoseBuffers).subspan(static_cast<std::size_t>(poseBuffer) * pose.size(), pose.size());
      EvaluateNode(node.inputs[1], clips, masks, ik, skeleton, over, poseBuffer + 1);
      if (IsOverlayAdditive(node)) {
         ApplyAdditive(pose, over, weight, mask, pose);
      } else {
         BlendPoses(pose, over, weight, mask, pose);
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
            EvaluateNode(input.node, clips, masks, ik, skeleton, pose, poseBuffer);
         } else {
            EvaluateNode(input.node, clips, masks, ik, skeleton, buffer, poseBuffer + 1);
            BlendPoses(pose, buffer, input.weight / total, pose);
         }
      }
      return;
   }
   if (node.kind == AnimationNodeKind::StateMachine) {
      EvaluateStateMachine(index, clips, masks, ik, skeleton, pose, poseBuffer);
      InertializeStateMachine(node, pose);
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
   SampleClip(*clip, skeleton, GetSampleTime(node, *clip), pose);
   if (IsMirrored(node)) {
      if (node.isAdditive) {
         MirrorAdditivePose(skeleton, pose, m_MirrorScratch);
      } else {
         MirrorPose(skeleton, pose, m_MirrorScratch);
      }
   }
}


bool
AnimationGraphInstance::IsMirrored(const AnimationGraphNode& node) const {
   return node.mirror != NoAnimationValue && m_Values[node.mirror] != 0.0f;
}


// How many seconds into its clip a Play Clip or Sample Clip is.
float
AnimationGraphInstance::GetSampleTime(const AnimationGraphNode& node, const Clip& clip) const {
   const float time = node.kind == AnimationNodeKind::PlayClip ? m_Times[node.state] : m_Values[node.value];
   return ClampNormalizedTime(time) * clip.GetDuration();
}


bool
AnimationGraphInstance::IsOverlayAdditive(const AnimationGraphNode& node) const {
   return node.kind == AnimationNodeKind::Additive || (node.kind == AnimationNodeKind::OneShot && m_Graph->GetOneShots()[node.oneShot].isAdditive);
}


// The same choice of states as UpdateStateMachine makes.
void
AnimationGraphInstance::EvaluateStateMachine(const uint32_t index, const std::span<const Clip* const> clips, const std::span<const std::span<const float>> masks, const AnimationIKInputs& ik, const Skeleton& skeleton, const std::span<rtm::vqvf> pose, const uint32_t poseBuffer) {
   const AnimationGraphNode& node = m_Graph->GetNodes()[index];
   const AnimationStateMachine& machine = m_Graph->GetStateMachines()[node.stateMachine];
   MachineState& state = m_Machines[node.stateMachine];
   const uint32_t from = machine.states[state.current].node;
   if (!state.transition) {
      EvaluateNode(from, clips, masks, ik, skeleton, pose, poseBuffer);
      return;
   }
   const AnimationStateTransition& transition = machine.transitions[*state.transition];
   const uint32_t to = machine.states[transition.target].node;
   MachinePoses& poses = m_MachinePoses[node.stateMachine];
   const float weight = GetTransitionWeight(node);
   if (weight >= 1.0f - NegligibleBlendWeight) {
      EvaluateNode(to, clips, masks, ik, skeleton, pose, poseBuffer);
   } else {
      // A held pose of another skeleton's size (the graph used with another skeleton since)
      // cannot be faded from; the current state stands in, as when there is none.
      if (state.isFromHeldPose && poses.held.size() == pose.size()) {
         std::ranges::copy(poses.held, pose.begin());
      } else {
         EvaluateNode(from, clips, masks, ik, skeleton, pose, poseBuffer);
      }
      if (weight > NegligibleBlendWeight) {
         const std::span<rtm::vqvf> buffer = std::span(m_PoseBuffers).subspan(static_cast<std::size_t>(poseBuffer) * pose.size(), pose.size());
         EvaluateNode(to, clips, masks, ik, skeleton, buffer, poseBuffer + 1);
         BlendPoses(pose, buffer, weight, pose);
      }
   }
   // Kept in case a transition interrupts this one in the next update, to fade from. Taken
   // before any inertialized offset is added, which the held pose would otherwise carry twice:
   // the offset goes on decaying on top of whatever the machine shows.
   if (transition.isInterruptible) {
      poses.last.assign(pose.begin(), pose.end());
      EvaluateCurves(index, clips, poses.lastCurves);
      state.hasLastPose = true;
   }
}


// The same choices as EvaluateNode and EvaluateStateMachine make, and buffers used as a stack in the
// same way.
void
AnimationGraphInstance::EvaluateCurves(const uint32_t index, const std::span<const Clip* const> clips, CurveValues& curves, const uint32_t curveBuffer) {
   const AnimationGraphNode& node = m_Graph->GetNodes()[index];
   switch (node.kind) {
      case AnimationNodeKind::PlayClip:
      case AnimationNodeKind::SampleClip: {
         const Clip* clip = FindClip(node, clips);
         if (clip == nullptr) {
            curves.clear();
            return;
         }
         SampleCurves(*clip, GetSampleTime(node, *clip), curves);
         if (IsMirrored(node)) {
            MirrorCurves(curves);
         }
         return;
      }
      case AnimationNodeKind::IK:
         EvaluateCurves(node.inputs[0], clips, curves, curveBuffer);
         return;
      case AnimationNodeKind::LayeredBlend:
      case AnimationNodeKind::Additive:
      case AnimationNodeKind::OneShot: {
         EvaluateCurves(node.inputs[0], clips, curves, curveBuffer);
         // A layer over part of the body leaves the base's curves alone (see Curves.h).
         const float weight = GetOverlayWeight(node);
         if (weight <= NegligibleBlendWeight || node.mask != NoBoneMask) {
            return;
         }
         EvaluateCurves(node.inputs[1], clips, m_CurveBuffers[curveBuffer], curveBuffer + 1);
         if (IsOverlayAdditive(node)) {
            AddCurves(curves, m_CurveBuffers[curveBuffer], weight);
         } else {
            BlendCurves(curves, m_CurveBuffers[curveBuffer], weight);
         }
         return;
      }
      case AnimationNodeKind::BlendSpace: {
         float total = 0.0f;
         const MixedInputs mixed = GetMixedInputs(node);
         for (const MixedInput& input : mixed.Get()) {
            total += input.weight;
            if (&input == mixed.Get().data()) {
               EvaluateCurves(input.node, clips, curves, curveBuffer);
            } else {
               EvaluateCurves(input.node, clips, m_CurveBuffers[curveBuffer], curveBuffer + 1);
               BlendCurves(curves, m_CurveBuffers[curveBuffer], input.weight / total);
            }
         }
         return;
      }
      case AnimationNodeKind::StateMachine: {
         const AnimationStateMachine& machine = m_Graph->GetStateMachines()[node.stateMachine];
         const MachineState& state = m_Machines[node.stateMachine];
         const uint32_t from = machine.states[state.current].node;
         if (!state.transition) {
            EvaluateCurves(from, clips, curves, curveBuffer);
            return;
         }
         const uint32_t to = machine.states[machine.transitions[*state.transition].target].node;
         const float weight = GetTransitionWeight(node);
         if (weight >= 1.0f - NegligibleBlendWeight) {
            EvaluateCurves(to, clips, curves, curveBuffer);
            return;
         }
         if (state.isFromHeldPose) {
            curves = m_MachinePoses[node.stateMachine].heldCurves;
         } else {
            EvaluateCurves(from, clips, curves, curveBuffer);
         }
         if (weight > NegligibleBlendWeight) {
            EvaluateCurves(to, clips, m_CurveBuffers[curveBuffer], curveBuffer + 1);
            BlendCurves(curves, m_CurveBuffers[curveBuffer], weight);
         }
         return;
      }
   }
}


void
AnimationGraphInstance::ReadPoseCurves(const uint32_t pose, const std::span<const Clip* const> clips) {
   if (std::ranges::contains(m_Graph->GetCurveSlots(), pose, &AnimationCurveSlot::pose)) {
      EvaluateCurves(pose, clips, m_ReadCurves);
      WriteCurveSlots(pose, m_ReadCurves);
   }
}


void
AnimationGraphInstance::WriteCurveSlots(const uint32_t pose, const std::span<const CurveValue> curves) {
   for (const AnimationCurveSlot& curve : m_Graph->GetCurveSlots()) {
      if (curve.pose == pose) {
         m_Values[curve.slot] = FindCurveValue(curves, curve.name).value_or(0.0f);
      }
   }
}


void
AnimationGraphInstance::InertializeStateMachine(const AnimationGraphNode& node, const std::span<rtm::vqvf> pose) {
   if (!m_IsMachineInertialized[node.stateMachine]) {
      return;
   }
   MachineState& state = m_Machines[node.stateMachine];
   MachinePoses& poses = m_MachinePoses[node.stateMachine];
   if (state.inertialization && state.isInertializationPending) {
      state.isInertializationPending = false;
      // The pose to carry on from must be the one shown in the update before this one; its
      // velocity, from the one shown in the update before that.
      const bool hasSource = poses.shownUpdate + 1 == m_UpdateCount && poses.shown.size() == pose.size();
      if (hasSource) {
         const bool hasVelocity = poses.shownBeforeUpdate + 1 == poses.shownUpdate && poses.shownBefore.size() == pose.size();
         poses.offsets.resize(pose.size());
         MeasureInertialization(poses.shown, hasVelocity ? poses.shownBefore : poses.shown, hasVelocity ? poses.shownStep : 0.0f, pose, poses.offsets);
      } else {
         state.inertialization.reset();
      }
   }
   if (state.inertialization && poses.offsets.size() == pose.size()) {
      const float duration = m_Graph->GetStateMachines()[node.stateMachine].transitions[*state.inertialization].duration;
      ApplyInertialization(poses.offsets, state.inertializationElapsed, duration, pose);
   }
   std::swap(poses.shown, poses.shownBefore);
   poses.shownBeforeUpdate = poses.shownUpdate;
   poses.shown.assign(pose.begin(), pose.end());
   poses.shownUpdate = m_UpdateCount;
   poses.shownStep = state.lastStep;
}


// The node is left out, passing its input through, at a negligible weight (as a blend leaves out
// an input), or without a chain or a target to solve with.
void
AnimationGraphInstance::ApplyIKNode(const AnimationGraphNode& node, const AnimationIKInputs& ik, const Skeleton& skeleton, const std::span<rtm::vqvf> pose) {
   AnimationIKState& state = m_IKStates[node.ik];
   const AnimationIK& settings = m_Graph->GetIKs()[node.ik];
   const float weight = GetBlendWeight(node);
   if (weight <= NegligibleBlendWeight) {
      state.status = IKNodeStatus::Skipped;
      return;
   }
   if (ik.chains.empty() || ik.chains[node.ik].joints.empty()) {
      state.status = IKNodeStatus::NoChain;
      return;
   }
   // A value is there if it is linked (or written on the node), and, if it is a Target
   // Transform's output, while that node's target has a value.
   const auto hasValue = [&](const AnimationIKValue& value) {
      return value.slot != NoValueSlot && (value.target == NoTarget || m_IsTargetSet[value.target]);
   };
   if (!hasValue(settings.position)) {
      state.status = IKNodeStatus::NoTargetValue;
      return;
   }
   AnimationIKGoal goal{.position = rtm::vector_load3(&m_Values[settings.position.slot])};
   if (hasValue(settings.rotation)) {
      goal.rotation = rtm::quat_normalize(rtm::quat_load(&m_Values[settings.rotation.slot]));
      if (settings.targetRotationWeight != NoValueSlot) {
         // Written out rather than std::clamp, as in GetBlendWeight, so that a NaN becomes 0.
         const float rotationWeight = m_Values[settings.targetRotationWeight];
         goal.rotationWeight = rotationWeight > 0.0f ? std::min(rotationWeight, 1.0f) : 0.0f;
      }
   }
   if (hasValue(settings.pole)) {
      goal.pole = rtm::vector_load3(&m_Values[settings.pole.slot]);
   }
   const IKResult result = ApplyIK(settings, ik.chains[node.ik], skeleton, goal, weight, pose, m_IKScratch, ik.jointLimits);

   const auto toArray = [](const rtm::vector4f& vector) {
      std::array<float, 3> values = {};
      rtm::vector_store3(vector, values.data());
      return values;
   };
   state = {
      .status = IKNodeStatus::Solved,
      .isReached = result.isReached,
      .error = result.error,
      .target = toArray(goal.position),
      .pole = goal.pole ? std::optional(toArray(*goal.pole)) : std::nullopt,
   };
}


// The action's weight is the node's weight times an envelope that rises over the blend-in, from
// when the shot started, and falls over the blend-out, to when it ends: the smaller of the two
// ramps, so a shot shorter than both blends together peaks below full weight rather than jumping.
void
AnimationGraphInstance::UpdateOneShot(const AnimationGraphNode& node, const std::span<const Clip* const> clips, const float deltaTime) {
   const AnimationOneShot& settings = m_Graph->GetOneShots()[node.oneShot];
   OneShotState& state = m_OneShots[node.oneShot];
   const uint32_t action = node.inputs[1];
   if (!state.isPlaying && m_Values[settings.trigger] != 0.0f) {
      Restart(action, std::nullopt);
      state = {.isPlaying = true};
   }
   if (!state.isPlaying) {
      return;
   }

   // Asked before the action moves on, as an At End transition asks (see FindTransition).
   const float step = std::abs(deltaTime);
   const float direction = deltaTime < 0.0f ? -1.0f : 1.0f;
   const std::optional<float> remaining = GetRemainingTime(action, clips, direction);
   if (!remaining || *remaining <= step) {
      // Plays out what is left, so its last events fire, but no further: a looping clip would go
      // round into its next cycle.
      if (remaining && *remaining > 0.0f) {
         UpdateNode(action, clips, *remaining * direction, nullptr);
      }
      state = {};
      return;
   }
   UpdateNode(action, clips, deltaTime, nullptr);
   state.elapsed += step;
   float envelope = 1.0f;
   if (settings.blendInDuration > 0.0f) {
      envelope = std::min(envelope, state.elapsed / settings.blendInDuration);
   }
   if (settings.blendOutDuration > 0.0f) {
      envelope = std::min(envelope, (*remaining - step) / settings.blendOutDuration);
   }
   ReadPoseCurves(node.inputs[0], clips);
   state.weight = GetBlendWeight(node) * envelope;
}


float
AnimationGraphInstance::GetTransitionWeight(const AnimationGraphNode& node) const {
   const MachineState& state = m_Machines[node.stateMachine];
   if (!state.transition) {
      return 0.0f;
   }
   const float duration = m_Graph->GetStateMachines()[node.stateMachine].transitions[*state.transition].duration;
   return duration > 0.0f ? std::min(state.elapsed / duration, 1.0f) : 1.0f;
}


// Out of a transition, the machine first looks for one to start, so that a transition whose
// conditions became true since the last update starts now, and plays this update's time, rather
// than waiting for the next. Then the states in use are updated (see AnimationGraphInstance.h),
// each keeping its own time, as a state machine is in no sync group.
rtm::vqvf
AnimationGraphInstance::UpdateStateMachine(const AnimationGraphNode& node, const std::span<const Clip* const> clips, const float deltaTime) {
   const AnimationStateMachine& machine = m_Graph->GetStateMachines()[node.stateMachine];
   MachineState& state = m_Machines[node.stateMachine];

   const bool canStart = !state.isFinished && (!state.transition || machine.transitions[*state.transition].isInterruptible);
   // What of this update the state left plays, before an inertialized At End transition cuts to
   // the state entered, and the root motion it makes.
   float leftTime = 0.0f;
   rtm::vqvf leftMotion = rtm::vqv_identity();
   if (canStart) {
      if (const std::optional<uint32_t> transition = FindTransition(node, clips, deltaTime); transition && machine.transitions[*transition].target == ExitStateTarget) {
         // Finished: the state goes on playing (and a transition running goes on to its end),
         // but no other transition starts.
         state.isFinished = true;
      } else if (transition) {
         const AnimationStateTransition& starting = machine.transitions[*transition];
         const bool isInertialized = starting.blend == TransitionBlend::Inertialize;
         if (isInertialized && starting.isAtEnd && !state.transition) {
            // The state left plays out what it has left of this update, to its very end, and the
            // state entered plays the rest, so that the cut neither drops the end of the clip
            // (and its root motion) nor holds the character still for a step. A transition on
            // conditions cuts at the start of the update, as nothing ends within it.
            const float direction = deltaTime < 0.0f ? -1.0f : 1.0f;
            leftTime = std::clamp(GetRemainingTime(machine.states[state.current].node, clips, direction).value_or(0.0f), 0.0f, std::abs(deltaTime));
            if (leftTime > 0.0f) {
               leftMotion = UpdateNode(machine.states[state.current].node, clips, direction * leftTime, nullptr);
            }
         }
         if (state.transition) {
            // An interruption (see "Interruptions" in the header): the state being left stops
            // here, and the one being entered becomes the current state, which the new
            // transition leaves. The pose last shown is held, to fade from; an inertialized
            // transition needs no held pose, as it carries on from the pose shown.
            m_Events.push_back({.kind = AnimationGraphEventKind::StateExited, .stateMachine = node.stateMachine, .state = state.current});
            state.current = machine.transitions[*state.transition].target;
            state.isFromHeldPose = state.hasLastPose && !isInertialized;
            if (state.isFromHeldPose) {
               MachinePoses& poses = m_MachinePoses[node.stateMachine];
               std::swap(poses.held, poses.last);
               std::swap(poses.heldCurves, poses.lastCurves);
               state.heldMotion = state.lastMotion;
               state.heldStep = state.lastStep;
            }
         }
         // A synchronised transition starts the state entered where the one left is in its
         // cycle; any other, at its start.
         std::optional<float> time;
         if (starting.isSynchronised) {
            time = GetLeaderTime(machine.states[state.current].node);
         }
         Restart(machine.states[starting.target].node, time);
         state.hasLastPose = false;
         m_Events.push_back({.kind = AnimationGraphEventKind::StateEntered, .stateMachine = node.stateMachine, .state = starting.target, .timeInState = std::abs(deltaTime) - leftTime});
         if (isInertialized) {
            // A cut, for the first pass: the state left is exited now, and from here on only the
            // state entered plays. What is left of the transition is the offset, measured in the
            // next evaluation and decayed from there (see "Inertialization" in the header).
            m_Events.push_back({.kind = AnimationGraphEventKind::StateExited, .stateMachine = node.stateMachine, .state = state.current});
            state.current = starting.target;
            state.transition.reset();
            state.elapsed = 0.0f;
            state.isFromHeldPose = false;
            state.inertialization = *transition;
            state.inertializationElapsed = 0.0f;
            state.isInertializationPending = true;
         } else {
            state.transition = *transition;
            state.elapsed = 0.0f;
         }
      }
   }

   if (state.inertialization) {
      // Decays forwards whichever way the clips play, as a cross-fade runs. Once it is over, the
      // offset is nothing, so it is forgotten.
      state.inertializationElapsed += std::abs(deltaTime);
      if (state.inertializationElapsed >= machine.transitions[*state.inertialization].duration) {
         state.inertialization.reset();
         state.isInertializationPending = false;
      }
   }

   // The state entered moves on from where the state left stopped: in the character's space, the
   // later step comes first (see GetRootMotion in RootMotion.h).
   const float enteredTime = deltaTime < 0.0f ? deltaTime + leftTime : deltaTime - leftTime;
   const rtm::vqvf motion = rtm::vqv_mul(UpdateMachineStates(node, clips, enteredTime), leftMotion);
   state.lastMotion = motion;
   state.lastStep = std::abs(deltaTime);
   return motion;
}


// The states in use, updated: the current one, or, in a transition, both (or the state entered
// and the held pose), until the transition ends.
rtm::vqvf
AnimationGraphInstance::UpdateMachineStates(const AnimationGraphNode& node, const std::span<const Clip* const> clips, const float deltaTime) {
   const AnimationStateMachine& machine = m_Graph->GetStateMachines()[node.stateMachine];
   MachineState& state = m_Machines[node.stateMachine];
   const uint32_t from = machine.states[state.current].node;
   if (!state.transition) {
      return UpdateNode(from, clips, deltaTime, nullptr);
   }

   // A cross-fade runs forwards whichever way the clips play.
   const AnimationStateTransition& transition = machine.transitions[*state.transition];
   state.elapsed += std::abs(deltaTime);
   const float weight = GetTransitionWeight(node);
   const uint32_t to = machine.states[transition.target].node;
   // The same choices as EvaluateNode makes, from the weight the update ends with: a state at a
   // negligible weight neither moves nor is sampled.
   const bool isFromUsed = weight < 1.0f - NegligibleBlendWeight;
   const bool isToUsed = weight > NegligibleBlendWeight;
   rtm::vqvf fromMotion = rtm::vqv_identity();
   if (isFromUsed && state.isFromHeldPose) {
      // The held pose moves on as the machine moved before the interruption.
      fromMotion = state.heldStep > 0.0f ? ScaleRootMotion(state.heldMotion, std::abs(deltaTime) / state.heldStep) : rtm::vqv_identity();
   } else if (isFromUsed) {
      fromMotion = UpdateNode(from, clips, deltaTime, nullptr);
   }
   const rtm::vqvf toMotion = isToUsed ? UpdateNode(to, clips, deltaTime, nullptr) : rtm::vqv_identity();

   if (state.elapsed >= transition.duration) {
      m_Events.push_back({.kind = AnimationGraphEventKind::StateExited, .stateMachine = node.stateMachine, .state = state.current});
      state.current = transition.target;
      state.transition.reset();
      state.elapsed = 0.0f;
      state.isFromHeldPose = false;
      state.hasLastPose = false;
   }
   if (!isFromUsed) {
      return toMotion;
   }
   if (!isToUsed) {
      return fromMotion;
   }
   return BlendRootMotion(fromMotion, toMotion, weight);
}


// Transitions are tried in the order the compiler put them in (by priority, then as authored),
// Any State's before the state's own, and the first that can start wins, so a transition of
// higher priority is never passed over for a later one whose conditions also hold.
std::optional<uint32_t>
AnimationGraphInstance::FindTransition(const AnimationGraphNode& node, const std::span<const Clip* const> clips, const float deltaTime) const {
   const AnimationStateMachine& machine = m_Graph->GetStateMachines()[node.stateMachine];
   const MachineState& machineState = m_Machines[node.stateMachine];
   // In an (Interruptible) transition, the machine is as good as in the state it is going to.
   const uint32_t current = machineState.transition ? machine.transitions[*machineState.transition].target : machineState.current;
   const AnimationMachineState& state = machine.states[current];
   const auto canStart = [&](const AnimationStateTransition& transition) {
      if (!IsAnyGroupTrue(machine, transition)) {
         return false;
      }
      if (transition.isAtEnd) {
         // Asked before the state moves on in this update, so the question is whether it will be
         // close enough to its end once it has: within the duration, plus this update. An
         // inertialized transition stops the state at once, so it waits for the end itself.
         const float lead = transition.blend == TransitionBlend::Inertialize ? 0.0f : transition.duration;
         const std::optional<float> remaining = GetRemainingTime(state.node, clips, deltaTime < 0.0f ? -1.0f : 1.0f);
         if (!remaining || *remaining > lead + std::abs(deltaTime)) {
            return false;
         }
      }
      return true;
   };
   // Any State's transition to the state the machine is already in would restart it on every
   // update its conditions held, unless they hold for one update only, as a fired trigger does;
   // and only if it is inertialized, as a state cannot cross-fade from itself.
   for (uint32_t i = machine.firstAnyStateTransition; i < machine.firstAnyStateTransition + machine.anyStateTransitionCount; ++i) {
      const AnimationStateTransition& transition = machine.transitions[i];
      if ((transition.target != current || IsRestart(machine, transition)) && canStart(transition)) {
         return i;
      }
   }
   for (uint32_t i = state.firstTransition; i < state.firstTransition + state.transitionCount; ++i) {
      if (canStart(machine.transitions[i])) {
         return i;
      }
   }
   return std::nullopt;
}


// Whether a transition may restart the state it enters while the machine is already in it: one
// that cuts (inertialized), whose every group of conditions needs a trigger to have fired.
bool
AnimationGraphInstance::IsRestart(const AnimationStateMachine& machine, const AnimationStateTransition& transition) const {
   const std::span<const AnimationConditionGroup> groups = std::span(machine.groups).subspan(transition.firstGroup, transition.groupCount);
   return transition.blend == TransitionBlend::Inertialize && !groups.empty() && std::ranges::all_of(groups, [&](const AnimationConditionGroup& group) {
             return std::ranges::any_of(std::span(machine.conditions).subspan(group.firstCondition, group.conditionCount), [&](const AnimationTransitionCondition& condition) {
                return condition.test == TransitionTest::IsTrue && condition.value < m_Graph->GetInputs().size() && m_Graph->GetInputs()[condition.value].type == AnimationValueType::Trigger;
             });
          });
}


// Any group of conditions, all of whose conditions hold, lets a transition fire. No groups at all
// means it needs none.
bool
AnimationGraphInstance::IsAnyGroupTrue(const AnimationStateMachine& machine, const AnimationStateTransition& transition) const {
   const std::span<const AnimationConditionGroup> groups = std::span(machine.groups).subspan(transition.firstGroup, transition.groupCount);
   return groups.empty() || std::ranges::any_of(groups, [&](const AnimationConditionGroup& group) {
             return std::ranges::all_of(std::span(machine.conditions).subspan(group.firstCondition, group.conditionCount), [&](const AnimationTransitionCondition& condition) {
                return IsConditionTrue(condition);
             });
          });
}


uint32_t
AnimationGraphInstance::ChooseEntry(const AnimationStateMachine& machine) const {
   for (uint32_t i = machine.firstEntryTransition; i < machine.firstEntryTransition + machine.entryTransitionCount; ++i) {
      if (IsAnyGroupTrue(machine, machine.transitions[i])) {
         return machine.transitions[i].target;
      }
   }
   return machine.entry;
}


bool
AnimationGraphInstance::IsConditionTrue(const AnimationTransitionCondition& condition) const {
   const float value = m_Values[condition.value];
   switch (condition.test) {
      case TransitionTest::IsTrue:
         return value != 0.0f;
      case TransitionTest::IsFalse:
         return value == 0.0f;
      case TransitionTest::Greater:
         return value > condition.threshold;
      case TransitionTest::Less:
         return value < condition.threshold;
   }
   return false;
}


// From the normalized time of the clip that leads the pose and the rate its time goes at: a clip
// with half its length to go, at a rate of 0.5 clip lengths a second, has a second left. A
// looping clip reaches its end once in each cycle, so an At End transition from it starts near
// the end of whichever cycle it is in when its conditions hold. A State Machine's pose is led by
// its current state, or by the state it is going to, unless it has an Exit: then its end is
// when it finishes, rather than wherever the clip of the state it happens to be in ends. A
// layer, an additive, a One Shot or an IK node is led by its base, as for GetLeaderTime.
std::optional<float>
AnimationGraphInstance::GetRemainingTime(const uint32_t index, const std::span<const Clip* const> clips, const float direction) const {
   const AnimationGraphNode& node = m_Graph->GetNodes()[index];
   if (node.kind == AnimationNodeKind::LayeredBlend || node.kind == AnimationNodeKind::Additive || node.kind == AnimationNodeKind::OneShot || node.kind == AnimationNodeKind::IK) {
      return GetRemainingTime(node.inputs[0], clips, direction);
   }
   if (node.kind == AnimationNodeKind::StateMachine) {
      const AnimationStateMachine& machine = m_Graph->GetStateMachines()[node.stateMachine];
      const MachineState& state = m_Machines[node.stateMachine];
      if (machine.HasExit()) {
         return state.isFinished ? std::optional(0.0f) : std::nullopt;
      }
      const uint32_t leader = state.transition ? machine.transitions[*state.transition].target : state.current;
      return GetRemainingTime(machine.states[leader].node, clips, direction);
   }
   const std::optional<float> time = GetLeaderTime(index);
   const std::optional<float> rate = GetRate(index, clips);
   if (!time || !rate || *rate == 0.0f) {
      return std::nullopt;
   }
   const float forwardRate = *rate * direction;
   const float clamped = ClampNormalizedTime(*time);
   return forwardRate > 0.0f ? (1.0f - clamped) / forwardRate : clamped / -forwardRate;
}


void
AnimationGraphInstance::Restart(const uint32_t index, const std::optional<float> time) {
   const AnimationGraphNode& node = m_Graph->GetNodes()[index];
   switch (node.kind) {
      case AnimationNodeKind::PlayClip:
         m_Times[node.state] = time.value_or(m_Values[node.value] < 0.0f ? 1.0f : 0.0f);
         return;
      case AnimationNodeKind::SampleClip:
         return;
      case AnimationNodeKind::LayeredBlend:
      case AnimationNodeKind::Additive:
         for (const uint32_t input : node.inputs) {
            Restart(input, time);
         }
         return;
      case AnimationNodeKind::IK:
         Restart(node.inputs[0], time);
         return;
      case AnimationNodeKind::OneShot:
         // A shot playing when its state is left does not carry on when the state is entered
         // again: the action restarts only when the trigger fires.
         m_OneShots[node.oneShot] = {};
         Restart(node.inputs[0], time);
         return;
      case AnimationNodeKind::BlendSpace:
         m_Times[node.state] = time.value_or(0.0f);
         for (const uint32_t input : m_Graph->GetBlendSpaces()[node.blendSpace].inputs) {
            Restart(input, time);
         }
         return;
      case AnimationNodeKind::StateMachine: {
         const AnimationStateMachine& machine = m_Graph->GetStateMachines()[node.stateMachine];
         m_Machines[node.stateMachine] = {.current = ChooseEntry(machine)};
         Restart(machine.states[m_Machines[node.stateMachine].current].node, time);
         return;
      }
   }
}


// Nodes are matched by the authored node they were compiled from, which survives recompiling:
// node ids are kept in the graph file, while compiled indices change with every edit.
void
AnimationGraphInstance::CarryOver(const AnimationGraphInstance& previous) {
   const CompiledAnimationGraph& old = *previous.m_Graph;
   const std::span<const AnimationGraphInput> inputs = m_Graph->GetInputs();
   for (std::size_t i = 0; i < inputs.size(); ++i) {
      if (const std::optional<uint32_t> before = old.FindInput(inputs[i].name); before && old.GetInputs()[*before].type == inputs[i].type) {
         m_Values[i] = previous.m_Values[*before];
      }
   }
   const std::span<const AnimationVectorInput> vectorInputs = m_Graph->GetVectorInputs();
   for (uint32_t i = 0; i < vectorInputs.size(); ++i) {
      if (const std::optional<uint32_t> before = old.FindVectorInput(vectorInputs[i].name); before && old.GetVectorInputs()[*before].type == vectorInputs[i].type) {
         SetVectorInput(i, previous.GetVectorInput(*before));
      }
   }
   const std::span<const std::string> clipInputs = m_Graph->GetClipInputs();
   for (std::size_t i = 0; i < clipInputs.size(); ++i) {
      if (const std::optional<uint32_t> before = old.FindClipInput(clipInputs[i])) {
         m_Clips[i] = previous.m_Clips[*before];
      }
   }
   // For Curve nodes to read in the next update.
   m_Curves = previous.m_Curves;

   std::map<std::vector<NodeId>, uint32_t> oldNodes;
   for (uint32_t i = 0; i < old.GetNodes().size(); ++i) {
      if (!old.GetNodes()[i].source.empty()) {
         oldNodes.emplace(old.GetNodes()[i].source, i);
      }
   }
   for (const AnimationGraphNode& node : m_Graph->GetNodes()) {
      const auto found = oldNodes.find(node.source);
      if (found == oldNodes.end()) {
         continue;
      }
      const AnimationGraphNode& oldNode = old.GetNodes()[found->second];
      if (oldNode.kind != node.kind) {
         continue;
      }
      if (node.kind == AnimationNodeKind::PlayClip || node.kind == AnimationNodeKind::BlendSpace) {
         m_Times[node.state] = previous.m_Times[oldNode.state];
      } else if (node.kind == AnimationNodeKind::OneShot) {
         // The action's clips carry over their times by their own source paths.
         m_OneShots[node.oneShot] = previous.m_OneShots[oldNode.oneShot];
      } else if (node.kind == AnimationNodeKind::StateMachine) {
         // The state it was in, or going to, found among the new states by its authored node.
         const AnimationStateMachine& oldMachine = old.GetStateMachines()[oldNode.stateMachine];
         const MachineState& oldState = previous.m_Machines[oldNode.stateMachine];
         const uint32_t oldCurrent = oldState.transition ? oldMachine.transitions[*oldState.transition].target : oldState.current;
         const std::span<const AnimationMachineState> states = m_Graph->GetStateMachines()[node.stateMachine].states;
         const auto state = std::ranges::find(states, oldMachine.states[oldCurrent].source, &AnimationMachineState::source);
         if (state != states.end()) {
            m_Machines[node.stateMachine] = {.current = static_cast<uint32_t>(state - states.begin())};
         }
      }
   }
}

}
