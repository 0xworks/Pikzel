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
      throw std::invalid_argument(std::format("An animation graph of {} clips was given {}", graph.GetClips().size(), clips.size()));
   }
}

}


AnimationGraphInstance::AnimationGraphInstance(const CompiledAnimationGraph& graph)
: m_Graph(&graph)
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


std::span<float> AnimationGraphInstance::GetInputValues() {
   return std::span(m_Values).first(m_Graph->GetInputs().size());
}


std::span<const float> AnimationGraphInstance::GetInputValues() const {
   return std::span(m_Values).first(m_Graph->GetInputs().size());
}


void AnimationGraphInstance::Update(const std::span<const Clip* const> clips, const float deltaTime) {
   CheckClipCount(*m_Graph, clips);
   m_Events.clear();
   m_RootMotion = m_Graph->GetRoot() == NoAnimationNode ? rtm::vqv_identity() : UpdateNode(m_Graph->GetRoot(), clips, deltaTime);
}


void AnimationGraphInstance::EvaluatePose(const std::span<const Clip* const> clips, const Skeleton& skeleton, const std::span<rtm::vqvf> pose) {
   CheckClipCount(*m_Graph, clips);
   if (pose.size() != skeleton.GetJointCount()) {
      throw std::invalid_argument(std::format("Evaluating an animation graph for a skeleton of {} joints into a pose of {}", skeleton.GetJointCount(), pose.size()));
   }
   if (m_Graph->GetRoot() == NoAnimationNode) {
      std::ranges::copy(skeleton.GetRestPose(), pose.begin());
      return;
   }
   m_PoseBuffers.resize(static_cast<std::size_t>(m_Graph->GetPoseBufferCount()) * skeleton.GetJointCount());
   EvaluateNode(m_Graph->GetRoot(), clips, skeleton, pose, 0);
}


const rtm::vqvf& AnimationGraphInstance::GetRootMotion() const {
   return m_RootMotion;
}


std::span<const AnimationGraphEvent> AnimationGraphInstance::GetEvents() const {
   return m_Events;
}


float AnimationGraphInstance::GetBlendWeight(const AnimationGraphNode& node) const {
   // Written out rather than std::clamp, which would let a NaN through: here it becomes 0.
   const float weight = m_Values[node.value];
   return weight > 0.0f ? std::min(weight, 1.0f) : 0.0f;
}


// Returns the root motion of the node's pose in this update. A Play Clip has its clip's: a Sample
// Clip's time is set rather than played, which moves nothing, as scrubbing moves nothing. A Blend
// blends its inputs', keeping the character's speed (see BlendRootMotion).
//
// A Blend moves on the time of only the inputs it uses. One at a negligible weight is left where
// it is, as if it were not in the graph, so a Play Clip blended out and back in carries on from
// where it was rather than from wherever it would have got to unseen. The events of both inputs
// in use are reported, whatever their weights.
rtm::vqvf AnimationGraphInstance::UpdateNode(const uint32_t index, const std::span<const Clip* const> clips, const float deltaTime) {
   const AnimationGraphNode& node = m_Graph->GetNodes()[index];
   if (node.kind == AnimationNodeKind::Blend) {
      const float weight = GetBlendWeight(node);
      if (weight <= NegligibleBlendWeight) {
         return UpdateNode(node.inputs[0], clips, deltaTime);
      }
      if (weight >= 1.0f - NegligibleBlendWeight) {
         return UpdateNode(node.inputs[1], clips, deltaTime);
      }
      const rtm::vqvf a = UpdateNode(node.inputs[0], clips, deltaTime);
      const rtm::vqvf b = UpdateNode(node.inputs[1], clips, deltaTime);
      return BlendRootMotion(a, b, weight);
   }

   const Clip* clip = clips[node.clip];
   if (node.kind != AnimationNodeKind::PlayClip || clip == nullptr) {
      return rtm::vqv_identity();
   }

   // As the AnimationSystem plays an Animator's clip (see AnimationSystem::Update).
   float& time = m_Times[node.state];
   const float speed = m_Values[node.value];
   const float startTime = ClampNormalizedTime(time);
   const PlaybackStep step = AdvancePlayback(time, clip->GetDuration(), deltaTime, speed, node.isLooping);
   const PlaybackSpan span{.startTime = startTime, .endTime = time, .loopCount = step.loopCount, .isBackwards = speed * deltaTime < 0.0f};

   m_CrossedEvents.clear();
   FindCrossedEvents(*clip, span, m_CrossedEvents);
   for (const uint32_t event : m_CrossedEvents) {
      m_Events.push_back({.clip = node.clip, .event = event});
   }
   // Qualified, as the member GetRootMotion would otherwise hide the free function.
   return Pikzel::GetRootMotion(*clip, span);
}


// Writes the node's pose into pose. A Blend's inputs are evaluated depth first: a into pose
// itself, then b into pose buffer poseBuffer, after which the two are blended into pose. b's own
// blends use the buffers after poseBuffer, while a's, which are done with by the time b starts,
// can use poseBuffer itself. So the buffers are a stack, as deep as blends are nested in b
// inputs, and the compiled graph has counted how deep that is (GetPoseBufferCount).
void AnimationGraphInstance::EvaluateNode(const uint32_t index, const std::span<const Clip* const> clips, const Skeleton& skeleton, const std::span<rtm::vqvf> pose, const uint32_t poseBuffer) {
   const AnimationGraphNode& node = m_Graph->GetNodes()[index];
   if (node.kind == AnimationNodeKind::Blend) {
      // The same choice of inputs as UpdateNode makes, so that an input whose time did not move
      // is not sampled either.
      const float weight = GetBlendWeight(node);
      if (weight <= NegligibleBlendWeight) {
         EvaluateNode(node.inputs[0], clips, skeleton, pose, poseBuffer);
         return;
      }
      if (weight >= 1.0f - NegligibleBlendWeight) {
         EvaluateNode(node.inputs[1], clips, skeleton, pose, poseBuffer);
         return;
      }
      const std::span<rtm::vqvf> b = std::span(m_PoseBuffers).subspan(static_cast<std::size_t>(poseBuffer) * pose.size(), pose.size());
      EvaluateNode(node.inputs[0], clips, skeleton, pose, poseBuffer);
      EvaluateNode(node.inputs[1], clips, skeleton, b, poseBuffer + 1);
      BlendPoses(pose, b, weight, pose);
      return;
   }

   const Clip* clip = clips[node.clip];
   if (clip == nullptr) {
      std::ranges::copy(skeleton.GetRestPose(), pose.begin());
      return;
   }
   const float time = node.kind == AnimationNodeKind::PlayClip ? m_Times[node.state] : m_Values[node.value];
   SampleClip(*clip, skeleton, ClampNormalizedTime(time) * clip->GetDuration(), pose);
}

}
