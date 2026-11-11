#include "Pikzel/Animation/AnimationGraphInstance.h"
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


void AnimationGraphInstance::EvaluatePose(const std::span<const Clip* const> clips, const Skeleton& skeleton, const std::span<rtm::vqvf> pose) const {
   CheckClipCount(*m_Graph, clips);
   if (pose.size() != skeleton.GetJointCount()) {
      throw std::invalid_argument(std::format("Evaluating an animation graph for a skeleton of {} joints into a pose of {}", skeleton.GetJointCount(), pose.size()));
   }
   if (m_Graph->GetRoot() == NoAnimationNode) {
      std::ranges::copy(skeleton.GetRestPose(), pose.begin());
      return;
   }
   EvaluateNode(m_Graph->GetRoot(), clips, skeleton, pose);
}


const rtm::vqvf& AnimationGraphInstance::GetRootMotion() const {
   return m_RootMotion;
}


std::span<const AnimationGraphEvent> AnimationGraphInstance::GetEvents() const {
   return m_Events;
}


// Returns the root motion of the node's pose in this update. Only a Play Clip has any: a Sample
// Clip's time is set rather than played, which moves nothing, as scrubbing moves nothing.
rtm::vqvf AnimationGraphInstance::UpdateNode(const uint32_t index, const std::span<const Clip* const> clips, const float deltaTime) {
   const AnimationGraphNode& node = m_Graph->GetNodes()[index];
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


void AnimationGraphInstance::EvaluateNode(const uint32_t index, const std::span<const Clip* const> clips, const Skeleton& skeleton, const std::span<rtm::vqvf> pose) const {
   const AnimationGraphNode& node = m_Graph->GetNodes()[index];
   const Clip* clip = clips[node.clip];
   if (clip == nullptr) {
      std::ranges::copy(skeleton.GetRestPose(), pose.begin());
      return;
   }
   const float time = node.kind == AnimationNodeKind::PlayClip ? m_Times[node.state] : m_Values[node.value];
   SampleClip(*clip, skeleton, ClampNormalizedTime(time) * clip->GetDuration(), pose);
}

}
