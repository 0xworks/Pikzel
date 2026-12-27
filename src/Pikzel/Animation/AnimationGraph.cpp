#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Graph/GraphAlgorithms.h"
#include "Pikzel/Graph/GraphValidation.h"
#include "Pikzel/Graph/NodeRegistry.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <any>
#include <cmath>
#include <format>
#include <initializer_list>
#include <map>
#include <numeric>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace Pikzel {

namespace {

// Checks a blend space's samples (see the constructor), and works out its triangulation.
void
PrepareBlendSpace(const uint32_t index, AnimationBlendSpace& blendSpace) {
   const std::size_t count = blendSpace.inputs.size();
   if (count == 0) {
      throw std::invalid_argument(std::format("Blend space {} of an animation graph has no samples", index));
   }
   if (blendSpace.IsTwoDimensional()) {
      if (blendSpace.points.size() != count || !blendSpace.positions.empty()) {
         throw std::invalid_argument(std::format("Blend space {} of an animation graph has {} samples but {} points", index, count, blendSpace.points.size()));
      }
      for (std::size_t i = 0; i < count; ++i) {
         const std::array<float, 2>& point = blendSpace.points[i];
         if (!std::isfinite(point[0]) || !std::isfinite(point[1])) {
            throw std::invalid_argument(std::format("Blend space {} of an animation graph has a point that is not finite", index));
         }
         if (std::find(blendSpace.points.begin(), blendSpace.points.begin() + static_cast<std::ptrdiff_t>(i), point) != blendSpace.points.begin() + static_cast<std::ptrdiff_t>(i)) {
            throw std::invalid_argument(std::format("Blend space {} of an animation graph has two samples at ({}, {})", index, point[0], point[1]));
         }
      }
      blendSpace.triangulation = TriangulateBlendSpace(blendSpace.points);
      return;
   }
   if (blendSpace.positions.size() != count) {
      throw std::invalid_argument(std::format("Blend space {} of an animation graph has {} samples but {} positions", index, count, blendSpace.positions.size()));
   }
   for (std::size_t i = 0; i < count; ++i) {
      if (!std::isfinite(blendSpace.positions[i]) || (i > 0 && !(blendSpace.positions[i - 1] < blendSpace.positions[i]))) {
         throw std::invalid_argument(std::format("Blend space {} of an animation graph has positions that are not finite, sorted and apart", index));
      }
   }
   blendSpace.triangulation = {};
}


// Checks a blend space's unsynchronised samples: sorted, apart, and samples it has.
void
CheckUnsynchronisedSamples(const uint32_t index, const AnimationBlendSpace& blendSpace) {
   const std::vector<uint32_t>& samples = blendSpace.unsynchronised;
   for (std::size_t i = 0; i < samples.size(); ++i) {
      if (samples[i] >= blendSpace.inputs.size() || (i > 0 && !(samples[i - 1] < samples[i]))) {
         throw std::invalid_argument(std::format("Blend space {} of an animation graph has unsynchronised samples that are not its samples, sorted and apart", index));
      }
   }
}


// Whether a test can be made of a graph input of the type: a Bool on or off, a trigger only on
// (it is off in every update but the one it fires in), a Float compared with a value.
bool
CanTest(const AnimationValueType type, const TransitionTest test) {
   switch (test) {
      case TransitionTest::IsTrue:
         return type == AnimationValueType::Bool || type == AnimationValueType::Trigger;
      case TransitionTest::IsFalse:
         return type == AnimationValueType::Bool;
      case TransitionTest::Greater:
      case TransitionTest::Less:
         return type == AnimationValueType::Float;
   }
   return false;
}


// Checks a state machine's ranges and indices (see the constructor). Its states' poses are
// checked by the caller, as any node's inputs are.
void
CheckStateMachine(const uint32_t index, const AnimationStateMachine& machine, const std::span<const AnimationGraphInput> inputs) {
   const auto fail = [&](const std::string_view problem) {
      throw std::invalid_argument(std::format("State machine {} of an animation graph {}", index, problem));
   };
   if (machine.states.empty()) {
      fail("has no states");
   }
   if (machine.entry >= machine.states.size()) {
      fail(std::format("starts in state {}, but there are only {}", machine.entry, machine.states.size()));
   }
   // Each state's transitions follow the last state's, so that every transition belongs to
   // exactly one state, and likewise each transition's groups and each group's conditions.
   uint32_t nextTransition = 0;
   for (const AnimationMachineState& state : machine.states) {
      if (state.firstTransition != nextTransition || state.transitionCount > machine.transitions.size() - state.firstTransition) {
         fail("has a state whose transitions are not the ones after the state before's");
      }
      nextTransition += state.transitionCount;
   }
   // Any State's transitions follow, then the Entry node's choices, which are the last.
   if (machine.anyStateTransitionCount > 0 && (machine.firstAnyStateTransition != nextTransition || machine.anyStateTransitionCount > machine.transitions.size() - nextTransition)) {
      fail("has Any State transitions that are not the ones after the last state's");
   }
   nextTransition += machine.anyStateTransitionCount;
   if (machine.firstEntryTransition != nextTransition || machine.entryTransitionCount != machine.transitions.size() - nextTransition) {
      fail("has transitions that belong to no state, or Entry choices that are not the last transitions");
   }
   uint32_t nextGroup = 0;
   for (uint32_t i = 0; i < machine.transitions.size(); ++i) {
      const AnimationStateTransition& transition = machine.transitions[i];
      const bool isEntryChoice = i >= machine.firstEntryTransition;
      if (transition.target >= machine.states.size() && (transition.target != ExitStateTarget || isEntryChoice)) {
         fail(std::format("has a transition to state {}, but there are only {}", transition.target, machine.states.size()));
      }
      if (isEntryChoice && transition.groupCount == 0) {
         fail("has an Entry choice with no conditions, which would always hold");
      }
      if (!std::isfinite(transition.duration) || transition.duration < 0.0f) {
         fail("has a transition whose duration is not a finite number of seconds, 0 or more");
      }
      if (transition.firstGroup != nextGroup || transition.groupCount > machine.groups.size() - transition.firstGroup) {
         fail("has a transition whose condition groups are not the ones after the transition before's");
      }
      nextGroup += transition.groupCount;
   }
   if (nextGroup != machine.groups.size()) {
      fail("has condition groups that belong to no transition");
   }
   uint32_t nextCondition = 0;
   for (const AnimationConditionGroup& group : machine.groups) {
      if (group.conditionCount == 0) {
         fail("has a condition group with no conditions, which would always hold");
      }
      if (group.firstCondition != nextCondition || group.conditionCount > machine.conditions.size() - group.firstCondition) {
         fail("has a condition group whose conditions are not the ones after the group before's");
      }
      nextCondition += group.conditionCount;
   }
   if (nextCondition != machine.conditions.size()) {
      fail("has conditions that belong to no transition");
   }
   for (const AnimationTransitionCondition& condition : machine.conditions) {
      if (condition.value >= inputs.size()) {
         fail(std::format("tests value {}, which is not a graph input", condition.value));
      }
      if (!CanTest(inputs[condition.value].type, condition.test)) {
         fail(std::format("tests graph input '{}' in a way its type cannot be", inputs[condition.value].name));
      }
   }
}


// Checks an IK's joints (see the constructor). Its values are checked by the constructor, which
// knows the slots, and its input pose by the caller, as any node's inputs are.
void
CheckIKJoints(const uint32_t index, const AnimationIK& ik) {
   const auto fail = [&](const std::string_view problem) {
      throw std::invalid_argument(std::format("IK {} of an animation graph {}", index, problem));
   };
   const std::size_t jointCount = ik.joints.size();
   switch (ik.solver) {
      case IKSolverKind::TwoBone:
         if (jointCount != 1 && jointCount != 2) {
            fail("is two-bone IK, which names an end joint and perhaps a middle one");
         }
         break;
      case IKSolverKind::Aim:
      case IKSolverKind::Fabrik:
      case IKSolverKind::Ccd:
      case IKSolverKind::Dls:
         if (jointCount != 2) {
            fail("names a chain, by its first and last joints");
         }
         break;
      default:
         fail("is of no known kind");
   }
}

}


bool
AnimationBlendSpace::IsTwoDimensional() const {
   return !points.empty();
}


bool
AnimationBlendSpace::IsSynchronised(const uint32_t sample) const {
   return !std::ranges::binary_search(unsynchronised, sample);
}


bool
AnimationStateMachine::HasExit() const {
   return std::ranges::contains(transitions, ExitStateTarget, &AnimationStateTransition::target);
}


uint32_t
AnimationVectorInput::GetSlotCount() const {
   return type == AnimationVectorType::Vector3 ? 3 : 4;
}


CompiledAnimationGraph::CompiledAnimationGraph(std::vector<AnimationGraphNode> nodes, const uint32_t root, std::vector<AssetId> clips, std::vector<AnimationGraphInput> inputs, std::vector<float> constants, std::vector<std::string> clipInputs, std::vector<AssetId> masks, std::vector<AnimationBlendSpace> blendSpaces, std::vector<AnimationStateMachine> stateMachines, std::vector<AnimationIK> iks, std::vector<std::string> targetInputs, std::vector<AnimationVectorInput> vectorInputs, std::vector<AnimationTargetTransform> targetTransforms, std::vector<AnimationOneShot> oneShots, std::vector<AnimationCurveSlot> curveSlots)
: m_Nodes(std::move(nodes))
, m_Root(root)
, m_Clips(std::move(clips))
, m_Inputs(std::move(inputs))
, m_Constants(std::move(constants))
, m_ClipInputs(std::move(clipInputs))
, m_Masks(std::move(masks))
, m_BlendSpaces(std::move(blendSpaces))
, m_StateMachines(std::move(stateMachines))
, m_IKs(std::move(iks))
, m_TargetInputs(std::move(targetInputs))
, m_VectorInputs(std::move(vectorInputs))
, m_TargetTransforms(std::move(targetTransforms))
, m_OneShots(std::move(oneShots))
, m_CurveSlots(std::move(curveSlots)) {
   if (m_Nodes.empty() ? m_Root != NoAnimationNode : m_Root >= m_Nodes.size()) {
      throw std::invalid_argument(std::format("The root of an animation graph of {} nodes cannot be node {}", m_Nodes.size(), m_Root));
   }
   if (m_ClipInputs.size() > m_Clips.size()) {
      throw std::invalid_argument(std::format("An animation graph of {} clips cannot have {} clip inputs", m_Clips.size(), m_ClipInputs.size()));
   }
   // The Vector3 and Quaternion inputs' slots follow the other graph inputs', one after another.
   uint32_t firstConstant = static_cast<uint32_t>(m_Inputs.size());
   for (const AnimationVectorInput& input : m_VectorInputs) {
      if (input.slot != firstConstant) {
         throw std::invalid_argument(std::format("Graph input '{}' of an animation graph is at value {}, rather than {}, after the graph inputs before it", input.name, input.slot, firstConstant));
      }
      firstConstant += input.GetSlotCount();
   }
   const uint32_t valueCount = GetValueCount();
   // A node reads a value from a slot that must exist and, if it is a graph input's, be of the
   // type the node expects. Constants carry no type: the compiler writes them for the pin.
   const auto checkSlot = [&](const uint32_t node, const uint32_t slot, const AnimationValueType type) {
      if (slot >= valueCount) {
         throw std::invalid_argument(std::format("Node {} of an animation graph reads value {}, but there are only {}", node, slot, valueCount));
      }
      if (slot < m_Inputs.size() && m_Inputs[slot].type != type) {
         throw std::invalid_argument(std::format("Node {} of an animation graph reads graph input '{}', which is of the wrong type", node, m_Inputs[slot].name));
      }
      if (slot >= m_Inputs.size() && slot < firstConstant) {
         throw std::invalid_argument(std::format("Node {} of an animation graph reads value {}, part of a Vector3 or Quaternion graph input, as a number", node, slot));
      }
   };
   // Likewise a Vector3 or Quaternion, from its first slot: a constant's, that of a graph input of
   // its type, or a Target Transform's output.
   const auto checkVector = [&](const uint32_t ik, const AnimationIKValue& value, const AnimationVectorType type) {
      const auto fail = [&](const std::string_view problem) {
         throw std::invalid_argument(std::format("IK {} of an animation graph {}", ik, problem));
      };
      if (value.slot == NoValueSlot) {
         return;
      }
      const uint32_t count = type == AnimationVectorType::Vector3 ? 3 : 4;
      if (value.slot >= valueCount || valueCount - value.slot < count) {
         fail(std::format("reads values from {}, but there are only {}", value.slot, valueCount));
      }
      if (value.slot < firstConstant) {
         const auto input = std::ranges::find(m_VectorInputs, value.slot, &AnimationVectorInput::slot);
         if (input == m_VectorInputs.end() || input->type != type) {
            fail(std::format("reads value {}, which is not the start of a graph input of its type", value.slot));
         }
      }
      if (value.target != NoTarget && value.target >= m_TargetTransforms.size()) {
         fail(std::format("reads Target Transform {}, but there are only {}", value.target, m_TargetTransforms.size()));
      }
   };
   for (std::size_t i = 0; i < m_TargetTransforms.size(); ++i) {
      const AnimationTargetTransform& transform = m_TargetTransforms[i];
      if (transform.target >= m_TargetInputs.size()) {
         throw std::invalid_argument(std::format("Target Transform {} of an animation graph reads target {}, but there are only {}", i, transform.target, m_TargetInputs.size()));
      }
      const auto isConstant = [&](const uint32_t slot, const uint32_t count) {
         return slot >= firstConstant && slot < valueCount && valueCount - slot >= count;
      };
      if (!isConstant(transform.position, 3) || !isConstant(transform.rotation, 4)) {
         throw std::invalid_argument(std::format("Target Transform {} of an animation graph writes values that are not constants", i));
      }
   }
   for (const AnimationCurveSlot& curve : m_CurveSlots) {
      if (curve.slot < firstConstant || curve.slot >= valueCount) {
         throw std::invalid_argument(std::format("Curve '{}' of an animation graph writes value {}, which is not a constant", curve.name, curve.slot));
      }
      if (curve.pose != NoAnimationNode && curve.pose >= m_Nodes.size()) {
         throw std::invalid_argument(std::format("Curve '{}' of an animation graph is read from node {}, but there are only {}", curve.name, curve.pose, m_Nodes.size()));
      }
   }
   for (uint32_t i = 0; i < m_BlendSpaces.size(); ++i) {
      PrepareBlendSpace(i, m_BlendSpaces[i]);
      CheckUnsynchronisedSamples(i, m_BlendSpaces[i]);
   }
   // Whether each node is already some other node's input, and how many pose buffers evaluating
   // it takes.
   std::vector<bool> isUsed(m_Nodes.size(), false);
   std::vector<uint32_t> poseBuffers(m_Nodes.size(), 0);
   const auto useInput = [&](const uint32_t node, const uint32_t input) {
      if (input >= node) {
         throw std::invalid_argument(std::format("Node {} of an animation graph takes node {} as an input, but only nodes before it can be", node, input));
      }
      if (isUsed[input]) {
         throw std::invalid_argument(std::format("Node {} of an animation graph is the input of more than one node", input));
      }
      isUsed[input] = true;
   };
   std::vector<bool> isBlendSpaceUsed(m_BlendSpaces.size(), false);
   std::vector<bool> isStateMachineUsed(m_StateMachines.size(), false);
   std::vector<bool> isIKUsed(m_IKs.size(), false);
   std::vector<bool> isOneShotUsed(m_OneShots.size(), false);
   for (uint32_t i = 0; i < m_Nodes.size(); ++i) {
      const AnimationGraphNode& node = m_Nodes[i];
      // A State Machine reads no value of its own: its transitions test graph inputs.
      if (node.kind != AnimationNodeKind::StateMachine) {
         checkSlot(i, node.value, AnimationValueType::Float);
      }
      switch (node.kind) {
         case AnimationNodeKind::PlayClip:
         case AnimationNodeKind::SampleClip:
            if (node.clip >= m_Clips.size()) {
               throw std::invalid_argument(std::format("Node {} of an animation graph plays clip {}, but there are only {}", i, node.clip, m_Clips.size()));
            }
            if (node.kind == AnimationNodeKind::PlayClip) {
               m_StateCount = std::max(m_StateCount, node.state + 1);
            }
            if (node.mirror != NoAnimationValue) {
               checkSlot(i, node.mirror, AnimationValueType::Bool);
            }
            break;
         case AnimationNodeKind::OneShot: {
            if (node.oneShot >= m_OneShots.size()) {
               throw std::invalid_argument(std::format("Node {} of an animation graph uses One Shot {}, but there are only {}", i, node.oneShot, m_OneShots.size()));
            }
            if (isOneShotUsed[node.oneShot]) {
               throw std::invalid_argument(std::format("One Shot {} of an animation graph is used by more than one node", node.oneShot));
            }
            isOneShotUsed[node.oneShot] = true;
            const AnimationOneShot& oneShot = m_OneShots[node.oneShot];
            if (oneShot.trigger >= m_Inputs.size() || m_Inputs[oneShot.trigger].type != AnimationValueType::Trigger) {
               throw std::invalid_argument(std::format("One Shot {} of an animation graph is started by value {}, which is not a trigger graph input", node.oneShot, oneShot.trigger));
            }
            const auto isDuration = [](const float seconds) {
               return std::isfinite(seconds) && seconds >= 0.0f;
            };
            if (!isDuration(oneShot.blendInDuration) || !isDuration(oneShot.blendOutDuration)) {
               throw std::invalid_argument(std::format("One Shot {} of an animation graph has a blend duration that is not a finite number of seconds, 0 or more", node.oneShot));
            }
            // Its mask, inputs and pose buffers are those of a Layered Blend.
            [[fallthrough]];
         }
         case AnimationNodeKind::LayeredBlend:
         case AnimationNodeKind::Additive:
            if (node.mask != NoBoneMask && node.mask >= m_Masks.size()) {
               throw std::invalid_argument(std::format("Node {} of an animation graph uses bone mask {}, but there are only {}", i, node.mask, m_Masks.size()));
            }
            for (const uint32_t input : node.inputs) {
               useInput(i, input);
            }
            // The first input is evaluated into the node's own pose, and so needs only the
            // buffers its own inputs need. The second is evaluated into a buffer of its own,
            // which stays in use while the two are combined, so it needs one more than its
            // inputs do.
            poseBuffers[i] = std::max(poseBuffers[node.inputs[0]], poseBuffers[node.inputs[1]] + 1);
            break;
         case AnimationNodeKind::BlendSpace: {
            checkSlot(i, node.sync, AnimationValueType::Bool);
            m_StateCount = std::max(m_StateCount, node.state + 1);
            if (node.blendSpace >= m_BlendSpaces.size()) {
               throw std::invalid_argument(std::format("Node {} of an animation graph uses blend space {}, but there are only {}", i, node.blendSpace, m_BlendSpaces.size()));
            }
            if (isBlendSpaceUsed[node.blendSpace]) {
               throw std::invalid_argument(std::format("Blend space {} of an animation graph is used by more than one node", node.blendSpace));
            }
            isBlendSpaceUsed[node.blendSpace] = true;
            const AnimationBlendSpace& blendSpace = m_BlendSpaces[node.blendSpace];
            if (blendSpace.IsTwoDimensional()) {
               checkSlot(i, blendSpace.y, AnimationValueType::Float);
            }
            // Which sample is evaluated into the node's own pose, rather than into a buffer,
            // depends on the point as the graph plays, so every one is counted as needing a
            // buffer: at most one more than the samples need.
            for (const uint32_t input : blendSpace.inputs) {
               useInput(i, input);
               poseBuffers[i] = std::max(poseBuffers[i], poseBuffers[input] + 1);
            }
            break;
         }
         case AnimationNodeKind::StateMachine: {
            if (node.stateMachine >= m_StateMachines.size()) {
               throw std::invalid_argument(std::format("Node {} of an animation graph uses state machine {}, but there are only {}", i, node.stateMachine, m_StateMachines.size()));
            }
            if (isStateMachineUsed[node.stateMachine]) {
               throw std::invalid_argument(std::format("State machine {} of an animation graph is used by more than one node", node.stateMachine));
            }
            isStateMachineUsed[node.stateMachine] = true;
            CheckStateMachine(node.stateMachine, m_StateMachines[node.stateMachine], m_Inputs);
            // During a transition, either state may be the one evaluated into a buffer, so, as
            // for a Blend Space's samples, every state is counted as needing one.
            for (const AnimationMachineState& state : m_StateMachines[node.stateMachine].states) {
               useInput(i, state.node);
               poseBuffers[i] = std::max(poseBuffers[i], poseBuffers[state.node] + 1);
            }
            break;
         }
         case AnimationNodeKind::IK:
            if (node.ik >= m_IKs.size()) {
               throw std::invalid_argument(std::format("Node {} of an animation graph uses IK {}, but there are only {}", i, node.ik, m_IKs.size()));
            }
            if (isIKUsed[node.ik]) {
               throw std::invalid_argument(std::format("IK {} of an animation graph is used by more than one node", node.ik));
            }
            isIKUsed[node.ik] = true;
            CheckIKJoints(node.ik, m_IKs[node.ik]);
            if (m_IKs[node.ik].position.slot == NoValueSlot) {
               throw std::invalid_argument(std::format("IK {} of an animation graph has no target position", node.ik));
            }
            checkVector(node.ik, m_IKs[node.ik].position, AnimationVectorType::Vector3);
            checkVector(node.ik, m_IKs[node.ik].rotation, AnimationVectorType::Quaternion);
            checkVector(node.ik, m_IKs[node.ik].pole, AnimationVectorType::Vector3);
            if (m_IKs[node.ik].targetRotationWeight != NoValueSlot) {
               checkSlot(i, m_IKs[node.ik].targetRotationWeight, AnimationValueType::Float);
            }
            // The input is evaluated into the node's own pose and corrected there, so the node
            // needs no buffer of its own.
            useInput(i, node.inputs[0]);
            poseBuffers[i] = poseBuffers[node.inputs[0]];
            break;
         default:
            throw std::invalid_argument(std::format("Node {} of an animation graph is of no known kind", i));
      }
   }
   if (m_Root != NoAnimationNode) {
      if (isUsed[m_Root]) {
         throw std::invalid_argument(std::format("Node {}, the root of an animation graph, is also another node's input", m_Root));
      }
      m_PoseBufferCount = poseBuffers[m_Root];
   }
}


std::span<const AnimationGraphNode>
CompiledAnimationGraph::GetNodes() const {
   return m_Nodes;
}


uint32_t
CompiledAnimationGraph::GetRoot() const {
   return m_Root;
}


std::span<const AssetId>
CompiledAnimationGraph::GetClips() const {
   return m_Clips;
}


std::span<const AnimationGraphInput>
CompiledAnimationGraph::GetInputs() const {
   return m_Inputs;
}


std::span<const float>
CompiledAnimationGraph::GetConstants() const {
   return m_Constants;
}


std::span<const std::string>
CompiledAnimationGraph::GetClipInputs() const {
   return m_ClipInputs;
}


std::span<const AssetId>
CompiledAnimationGraph::GetMasks() const {
   return m_Masks;
}


std::span<const AnimationBlendSpace>
CompiledAnimationGraph::GetBlendSpaces() const {
   return m_BlendSpaces;
}


std::span<const AnimationStateMachine>
CompiledAnimationGraph::GetStateMachines() const {
   return m_StateMachines;
}


std::span<const AnimationIK>
CompiledAnimationGraph::GetIKs() const {
   return m_IKs;
}


std::span<const std::string>
CompiledAnimationGraph::GetTargetInputs() const {
   return m_TargetInputs;
}


std::span<const AnimationVectorInput>
CompiledAnimationGraph::GetVectorInputs() const {
   return m_VectorInputs;
}


std::span<const AnimationTargetTransform>
CompiledAnimationGraph::GetTargetTransforms() const {
   return m_TargetTransforms;
}


std::span<const AnimationCurveSlot>
CompiledAnimationGraph::GetCurveSlots() const {
   return m_CurveSlots;
}


std::span<const AnimationOneShot>
CompiledAnimationGraph::GetOneShots() const {
   return m_OneShots;
}


std::optional<uint32_t>
CompiledAnimationGraph::FindInput(const std::string_view name) const {
   const auto input = std::ranges::find(m_Inputs, name, &AnimationGraphInput::name);
   if (input == m_Inputs.end()) {
      return std::nullopt;
   }
   return static_cast<uint32_t>(input - m_Inputs.begin());
}


std::optional<uint32_t>
CompiledAnimationGraph::FindClipInput(const std::string_view name) const {
   const auto input = std::ranges::find(m_ClipInputs, name);
   if (input == m_ClipInputs.end()) {
      return std::nullopt;
   }
   return static_cast<uint32_t>(input - m_ClipInputs.begin());
}


std::optional<uint32_t>
CompiledAnimationGraph::FindTargetInput(const std::string_view name) const {
   const auto input = std::ranges::find(m_TargetInputs, name);
   if (input == m_TargetInputs.end()) {
      return std::nullopt;
   }
   return static_cast<uint32_t>(input - m_TargetInputs.begin());
}


std::optional<uint32_t>
CompiledAnimationGraph::FindVectorInput(const std::string_view name) const {
   const auto input = std::ranges::find(m_VectorInputs, name, &AnimationVectorInput::name);
   if (input == m_VectorInputs.end()) {
      return std::nullopt;
   }
   return static_cast<uint32_t>(input - m_VectorInputs.begin());
}


uint32_t
CompiledAnimationGraph::GetValueCount() const {
   uint32_t count = static_cast<uint32_t>(m_Inputs.size() + m_Constants.size());
   for (const AnimationVectorInput& input : m_VectorInputs) {
      count += input.GetSlotCount();
   }
   return count;
}


uint32_t
CompiledAnimationGraph::GetStateCount() const {
   return m_StateCount;
}


uint32_t
CompiledAnimationGraph::GetPoseBufferCount() const {
   return m_PoseBufferCount;
}


namespace {

// Compiles one graph, and the graphs nested in it. The parts of the compiled graph are built up
// here, and put together at the end, once everything has been checked.
//
// The constants' slots come after the graph inputs', and the number of graph inputs is known before
// any node is compiled, so a constant's slot is final as soon as it is made: there is no second
// pass to renumber slots, as the math compiler needs. Clip slots work the same way: the clip
// inputs' first, then the clips chosen on nodes. A Target Transform node's outputs take slots
// among the constants for the same reason.
//
// A state machine's states, and each State's graph, are graphs nested in the one being compiled,
// but they compile into the same flat arrays: a state's pose is a node like any other, the input
// of its State Machine node. Graph inputs are declared on the root graph and read from any graph
// below it, so their slots are shared by all. Only what is said about nodes differs, as a node's
// id is unique only in its own graph: each graph is compiled in a Scope saying where it is.
class Compiler {
public:
   Compiler(const Graph& graph, const NodeRegistry& registry, std::vector<Diagnostic>& diagnostics)
   : m_Graph(graph)
   , m_Registry(registry)
   , m_Diagnostics(diagnostics) {}

   std::optional<CompiledAnimationGraph> Compile() {
      // Every graph input gets a slot: a value slot for a Float, Bool or trigger, three or four for
      // a Vector3 or Quaternion, a clip slot for a clip. Animation graphs allow no other types (see
      // RegisterAnimationNodes), and validation reports any other, so the checks are guards.
      for (const GraphInput& input : m_Graph.GetInputs()) {
         if (input.type == GetFieldTypeName(FieldType::Float)) {
            const float* defaultValue = std::any_cast<float>(&input.defaultValue);
            m_Inputs.push_back({.name = input.name, .defaultValue = defaultValue != nullptr ? *defaultValue : 0.0f, .min = input.min, .max = input.max, .unit = input.unit});
         } else if (input.type == GetFieldTypeName(FieldType::Bool)) {
            const bool* defaultValue = std::any_cast<bool>(&input.defaultValue);
            m_Inputs.push_back({.name = input.name, .type = AnimationValueType::Bool, .defaultValue = defaultValue != nullptr && *defaultValue ? 1.0f : 0.0f});
         } else if (input.type == TriggerPinType) {
            // A trigger is off until it fires, whatever default the graph input was given.
            m_Inputs.push_back({.name = input.name, .type = AnimationValueType::Trigger});
         } else if (input.type == ClipPinType) {
            // A clip input may have no default: gameplay is then expected to give it one, and
            // until it does, the nodes playing it show the rest pose.
            const AssetId* defaultClip = std::any_cast<AssetId>(&input.defaultValue);
            m_ClipInputs.push_back(input.name);
            m_Clips.push_back(defaultClip != nullptr ? *defaultClip : AssetId{});
         } else if (input.type == GetFieldTypeName(FieldType::Vector3)) {
            const rtm::vector4f* defaultValue = std::any_cast<rtm::vector4f>(&input.defaultValue);
            AnimationVectorInput& vector = m_VectorInputs.emplace_back(AnimationVectorInput{.name = input.name});
            if (defaultValue != nullptr) {
               vector.defaultValue = {rtm::vector_get_x(*defaultValue), rtm::vector_get_y(*defaultValue), rtm::vector_get_z(*defaultValue), 0.0f};
            }
         } else if (input.type == GetFieldTypeName(FieldType::Quaternion)) {
            const rtm::quatf* defaultValue = std::any_cast<rtm::quatf>(&input.defaultValue);
            const rtm::quatf rotation = defaultValue != nullptr ? rtm::quat_normalize(*defaultValue) : rtm::quat_identity();
            m_VectorInputs.push_back({.name = input.name, .type = AnimationVectorType::Quaternion, .defaultValue = {rtm::quat_get_x(rotation), rtm::quat_get_y(rotation), rtm::quat_get_z(rotation), rtm::quat_get_w(rotation)}});
         } else if (input.type == TargetPinType) {
            // A target has no default: it has a value only once whoever plays the graph gives it one.
            m_TargetInputs.push_back(input.name);
         }
      }
      // The Vector3 and Quaternion inputs' slots follow the others', and the constants follow them.
      m_FirstConstant = static_cast<uint32_t>(m_Inputs.size());
      for (AnimationVectorInput& input : m_VectorInputs) {
         input.slot = m_FirstConstant;
         m_FirstConstant += input.GetSlotCount();
      }

      Scope root{.graph = m_Graph};
      std::optional<NodeId> output;
      for (const Node& node : m_Graph.GetNodes()) {
         if (node.type != OutputPoseNodeType) {
            continue;
         }
         if (output) {
            Error(root, node.id, {}, "An animation graph can have only one Output Pose node");
            return std::nullopt;
         }
         output = node.id;
      }
      if (!output) {
         Error(root, {}, {}, "An animation graph needs an Output Pose node");
         return std::nullopt;
      }

      // Validation has checked that the output's pose is linked, since it is required. The
      // output is a full pose, not an additive one.
      root.reached.insert(*output);
      const uint32_t rootNode = CompilePose(root, *FindLinkedNode(root, *output, "pose"), false);
      if (m_HasFailed) {
         return std::nullopt;
      }
      WarnAboutUnusedNodes(root, "Not connected to the output pose, so it does nothing");
      return CompiledAnimationGraph(std::move(m_Nodes), rootNode, std::move(m_Clips), std::move(m_Inputs), std::move(m_Constants), std::move(m_ClipInputs), std::move(m_Masks), std::move(m_BlendSpaces), std::move(m_StateMachines), std::move(m_IKs), std::move(m_TargetInputs), std::move(m_VectorInputs), std::move(m_TargetTransforms), std::move(m_OneShots), std::move(m_CurveSlots));
   }

private:
   // One graph being compiled: the root, a state machine's states, or a State's pose graph.
   struct Scope {
      const Graph& graph;
      // The ids of the nodes owning the graph, from the root down, as diagnostics name nodes:
      // empty for the root.
      std::vector<NodeId> path;
      // The nodes that lead to what the graph is for, to warn about the rest.
      std::unordered_set<NodeId> reached;
      // The nodes compiled as poses, to report a pose used twice.
      std::unordered_set<NodeId> compiledPoses;

      // The path of a node of the graph.
      std::vector<NodeId> MakePath(const NodeId node) const {
         std::vector<NodeId> nodePath = path;
         nodePath.push_back(node);
         return nodePath;
      }
   };

   void Report(const DiagnosticSeverity severity, const Scope& scope, const NodeId node, std::string pin, std::string message) {
      m_Diagnostics.push_back({
         .severity = severity,
         // A problem with a nested graph as a whole is shown on the node that owns it.
         .path = node == NodeId::Invalid ? scope.path : scope.MakePath(node),
         .pin = std::move(pin),
         .message = std::move(message),
      });
   }

   void Error(const Scope& scope, const NodeId node, std::string pin, std::string message) {
      Report(DiagnosticSeverity::Error, scope, node, std::move(pin), std::move(message));
      m_HasFailed = true;
   }

   // The node linked into the input pin of node, if any.
   static const Node* FindLinkedNode(const Scope& scope, const NodeId node, const std::string_view pin) {
      for (const Link& link : scope.graph.GetLinks()) {
         if (link.to.node == node && link.to.pin == pin) {
            return scope.graph.FindNode(link.from.node);
         }
      }
      return nullptr;
   }

   // Compiles the node that makes a pose, and returns its index among the compiled nodes.
   // isAdditive says whether the pose it makes must be additive (see AnimationNodes.h).
   //
   // This is where the tree of poses is followed down from the output: a node that takes poses
   // compiles each of its inputs first, by calling this for it. A node is added only once its
   // inputs have been, so inputs always come before the nodes that take them. Whether a pose is
   // additive is passed down the same way: a blend space's and a Layered Blend's inputs are of the
   // kind the node's own pose is, as is an Additive's base and a state machine's states, and an
   // Additive's additive input is additive.
   uint32_t CompilePose(Scope& scope, const Node& node, const bool isAdditive) {
      // A node reached a second time has its pose used twice, which the tree of poses does not
      // allow (see AnimationNodes.h).
      if (!scope.compiledPoses.insert(node.id).second) {
         Error(scope, node.id, "pose", "A pose can be used only once: add another node to use the same clip again");
         return 0;
      }
      scope.reached.insert(node.id);
      const NodeDescription& description = *m_Registry.FindNode(node.type);

      AnimationGraphNode compiled{.isAdditive = isAdditive, .source = scope.MakePath(node.id)};
      if (node.type == BlendSpace1DNodeType || node.type == BlendSpace2DNodeType) {
         return CompileBlendSpace(scope, node, description, std::move(compiled));
      }
      if (node.type == StateMachineNodeType) {
         return CompileStateMachine(scope, node, std::move(compiled));
      }
      if (node.type == TwoBoneIKNodeType || node.type == AimIKNodeType || node.type == FabrikNodeType || node.type == CcdIKNodeType || node.type == DlsIKNodeType) {
         return CompileIK(scope, node, description, std::move(compiled));
      }
      if (node.type == LayeredBlendNodeType || node.type == AdditiveNodeType) {
         const bool isLayer = node.type == LayeredBlendNodeType;
         compiled.kind = isLayer ? AnimationNodeKind::LayeredBlend : AnimationNodeKind::Additive;
         // Validation has checked that both inputs are linked, since they are required.
         const uint32_t base = CompilePose(scope, *FindLinkedNode(scope, node.id, "base"), isAdditive);
         const uint32_t over = isLayer ? CompilePose(scope, *FindLinkedNode(scope, node.id, "layer"), isAdditive) : CompilePose(scope, *FindLinkedNode(scope, node.id, "additive"), true);
         compiled.inputs = {base, over};
         compiled.value = CompileValue(scope, node, description, "weight", base);
         compiled.mask = CompileMask(node, description);
         return AddNode(std::move(compiled));
      }
      if (node.type == OneShotNodeType) {
         return CompileOneShot(scope, node, description, std::move(compiled));
      }

      std::string_view valuePin;
      if (node.type == PlayClipNodeType) {
         const auto& properties = std::any_cast<const PlayClipNode&>(node.properties);
         compiled.kind = AnimationNodeKind::PlayClip;
         compiled.isLooping = properties.IsLooping;
         compiled.state = m_StateCount++;
         compiled.mirror = CompileFlag(scope, node, description, "isMirrored");
         valuePin = "speed";
      } else if (node.type == SampleClipNodeType) {
         compiled.kind = AnimationNodeKind::SampleClip;
         compiled.mirror = CompileFlag(scope, node, description, "isMirrored");
         valuePin = "time";
      } else {
         Error(scope, node.id, {}, std::format("The animation graph compiler does not know '{}' nodes", node.type));
         return 0;
      }

      compiled.clip = CompileClip(scope, node, description);
      compiled.value = CompileValue(scope, node, description, valuePin);
      return AddNode(std::move(compiled));
   }

   // A One Shot: its base compiled as a Layered Blend's is, its action as an Additive's additive
   // input when it is additive and as a layer otherwise, and its trigger resolved to the trigger
   // graph input's slot.
   uint32_t CompileOneShot(Scope& scope, const Node& node, const NodeDescription& description, AnimationGraphNode compiled) {
      const auto& properties = std::any_cast<const OneShotNode&>(node.properties);
      const auto checkDuration = [&](const float seconds, const std::string_view field) {
         if (!std::isfinite(seconds) || seconds < 0.0f) {
            Error(scope, node.id, {}, std::format("The {} needs to be 0 seconds or more", MakeDisplayLabel(field)));
         }
         return std::max(seconds, 0.0f);
      };
      const AnimationOneShot oneShot{
         // Validation has checked that the trigger is linked, since it is required, and that what
         // is linked is a trigger graph input, as nothing else has the pin's type.
         .trigger = CompileValue(scope, node, description, "trigger"),
         .blendInDuration = checkDuration(properties.BlendInDuration, "blendInDuration"),
         .blendOutDuration = checkDuration(properties.BlendOutDuration, "blendOutDuration"),
         .isAdditive = properties.IsAdditive,
      };
      compiled.kind = AnimationNodeKind::OneShot;
      // Validation has checked that both poses are linked, since they are required.
      const uint32_t base = CompilePose(scope, *FindLinkedNode(scope, node.id, "base"), compiled.isAdditive);
      const uint32_t action = CompilePose(scope, *FindLinkedNode(scope, node.id, "action"), properties.IsAdditive || compiled.isAdditive);
      compiled.inputs = {base, action};
      compiled.value = CompileValue(scope, node, description, "weight", base);
      compiled.mask = CompileMask(node, description);
      compiled.oneShot = static_cast<uint32_t>(m_OneShots.size());
      m_OneShots.push_back(oneShot);
      return AddNode(std::move(compiled));
   }

   // An IK node: its input pose compiled as any node's is, its joints and settings copied from its
   // properties, and its target position, target rotation and pole resolved to value slots.
   uint32_t CompileIK(Scope& scope, const Node& node, const NodeDescription& description, AnimationGraphNode compiled) {
      if (compiled.isAdditive) {
         Error(scope, node.id, "pose", "IK corrects full poses, not the differences an Additive node adds: move it before the Additive node, or after it");
         return 0;
      }
      AnimationIK ik;
      const auto requireJoint = [&](const std::string& joint, const std::string_view field, const std::string_view what) {
         if (joint.empty()) {
            Error(scope, node.id, {}, std::format("Name the {} in the node's {}", what, MakeDisplayLabel(field)));
         }
         return joint;
      };
      if (node.type == TwoBoneIKNodeType) {
         const auto& properties = std::any_cast<const TwoBoneIKNode&>(node.properties);
         ik.solver = IKSolverKind::TwoBone;
         ik.joints = {requireJoint(properties.EndJoint, "endJoint", "joint to move onto the target")};
         if (!properties.MiddleJoint.empty()) {
            ik.joints.push_back(properties.MiddleJoint);
         }
      } else if (node.type == AimIKNodeType) {
         const auto& properties = std::any_cast<const AimIKNode&>(node.properties);
         ik.solver = IKSolverKind::Aim;
         // No first joint: the last joint turns alone.
         const std::string last = requireJoint(properties.LastJoint, "lastJoint", "joint carrying the ray");
         ik.joints = {properties.FirstJoint.empty() ? last : properties.FirstJoint, last};
         ik.aimAxis = properties.AimAxis;
         ik.upAxis = properties.UpAxis;
         ik.offset = properties.Offset;
         ik.maxAngle = properties.MaxAngle;
         ik.chainWeight = properties.ChainWeight;
      } else if (node.type == FabrikNodeType) {
         const auto& properties = std::any_cast<const FabrikNode&>(node.properties);
         ik.solver = IKSolverKind::Fabrik;
         ik.joints = {requireJoint(properties.FirstJoint, "firstJoint", "chain's first joint"), requireJoint(properties.LastJoint, "lastJoint", "chain's last joint")};
         ik.iterations = properties.Iterations;
         ik.tolerance = properties.Tolerance;
      } else if (node.type == CcdIKNodeType) {
         const auto& properties = std::any_cast<const CcdIKNode&>(node.properties);
         ik.solver = IKSolverKind::Ccd;
         ik.joints = {requireJoint(properties.FirstJoint, "firstJoint", "chain's first joint"), requireJoint(properties.LastJoint, "lastJoint", "chain's last joint")};
         ik.iterations = properties.Iterations;
         ik.tolerance = properties.Tolerance;
         ik.maxStepAngle = properties.MaxStepAngle;
         ik.isLimited = properties.IsLimited;
      } else {
         const auto& properties = std::any_cast<const DlsIKNode&>(node.properties);
         ik.solver = IKSolverKind::Dls;
         ik.joints = {requireJoint(properties.FirstJoint, "firstJoint", "chain's first joint"), requireJoint(properties.LastJoint, "lastJoint", "chain's last joint")};
         ik.iterations = properties.Iterations;
         ik.tolerance = properties.Tolerance;
         ik.maxStepAngle = properties.MaxStepAngle;
         ik.damping = properties.Damping;
         ik.rotationWeight = properties.RotationWeight;
         ik.isLimited = properties.IsLimited;
      }
      ik.position = CompileIKValue(scope, node, description, "target");
      ik.rotation = CompileIKValue(scope, node, description, "targetRotation");
      ik.pole = CompileIKValue(scope, node, description, "pole");

      compiled.kind = AnimationNodeKind::IK;
      // Validation has checked that the pose is linked, since it is required.
      compiled.inputs = {CompilePose(scope, *FindLinkedNode(scope, node.id, "input"), false), NoAnimationNode};
      compiled.value = CompileValue(scope, node, description, "weight", compiled.inputs[0]);
      if (ik.solver == IKSolverKind::TwoBone) {
         ik.targetRotationWeight = CompileValue(scope, node, description, "rotationWeight", compiled.inputs[0]);
      }
      compiled.ik = static_cast<uint32_t>(m_IKs.size());
      m_IKs.push_back(std::move(ik));
      return AddNode(std::move(compiled));
   }

   // Where an IK node's Vector3 or Quaternion input gets its value: the output of a Target
   // Transform node or a graph input linked into it, or else the value written on the node, as
   // constants. An input the node does not have, or an unlinked one with no field (a pole, a target
   // rotation), has none.
   AnimationIKValue CompileIKValue(Scope& scope, const Node& node, const NodeDescription& description, const std::string_view pinName) {
      const PinDescription* pin = description.FindPin(pinName);
      if (pin == nullptr) {
         return {};
      }
      const PinSource source = ResolveInput(scope.graph, node.id, description, *pin);
      if (source.IsLinked()) {
         const Node& from = *scope.graph.FindNode(source.link->from.node);
         if (from.type == TargetTransformNodeType) {
            scope.reached.insert(from.id);
            const uint32_t index = CompileTargetTransform(scope, from);
            const AnimationTargetTransform& transform = m_TargetTransforms[index];
            return {.slot = source.link->from.pin == "rotation" ? transform.rotation : transform.position, .target = index};
         }
         const GraphInputNode* input = FindLinkedGraphInput(scope, node, source, pinName);
         if (input == nullptr) {
            return {};
         }
         const auto found = std::ranges::find(m_VectorInputs, input->Input, &AnimationVectorInput::name);
         // Validation has checked that the graph input exists and is of the pin's type.
         PKZL_CORE_ASSERT(found != m_VectorInputs.end());
         return {.slot = found->slot};
      }
      if (!source.IsInline()) {
         return {};
      }
      // The IK nodes' only inputs bound to fields of this kind are their Vector3 target positions.
      const rtm::vector4f& value = source.field->Get<rtm::vector4f>(description.GetProperties(node.properties));
      return {.slot = AddConstants({rtm::vector_get_x(value), rtm::vector_get_y(value), rtm::vector_get_z(value)})};
   }

   // A Target Transform node, compiled the first time an IK node takes one of its outputs: its
   // target input, and slots for the position and rotation the instance writes there. Later
   // links from it share them.
   uint32_t CompileTargetTransform(Scope& scope, const Node& node) {
      const auto [found, isNew] = m_TargetTransformIndices.try_emplace({&scope.graph, node.id}, static_cast<uint32_t>(m_TargetTransforms.size()));
      if (!isNew) {
         return found->second;
      }
      const NodeDescription& description = *m_Registry.FindNode(node.type);
      // Validation has checked that the target is linked, since it is required, and that what is
      // linked is of its type, which only a target graph input can be.
      const PinSource source = ResolveInput(scope.graph, node.id, description, *description.FindPin("target"));
      const Node& from = *scope.graph.FindNode(source.link->from.node);
      scope.reached.insert(from.id);
      const auto target = std::ranges::find(m_TargetInputs, std::any_cast<const GraphInputNode&>(from.properties).Input);
      PKZL_CORE_ASSERT(target != m_TargetInputs.end());
      AnimationTargetTransform transform{.target = static_cast<uint32_t>(target - m_TargetInputs.begin())};
      transform.position = AddConstants({0.0f, 0.0f, 0.0f});
      transform.rotation = AddConstants({0.0f, 0.0f, 0.0f, 1.0f});
      m_TargetTransforms.push_back(transform);
      return found->second;
   }

   // The slot a Curve node's value is written into, shared by every input that reads the same curve
   // from the same pose (see AnimationCurveSlot).
   uint32_t CompileCurve(Scope& scope, const Node& node, const uint32_t pose) {
      scope.reached.insert(node.id);
      const std::string& name = std::any_cast<const CurveNode&>(node.properties).Name;
      if (name.empty()) {
         Error(scope, node.id, {}, "Name the curve to read in the node's Name");
         return 0;
      }
      const auto found = std::ranges::find_if(m_CurveSlots, [&](const AnimationCurveSlot& curve) {
         return curve.name == name && curve.pose == pose;
      });
      if (found != m_CurveSlots.end()) {
         return found->slot;
      }
      const uint32_t slot = AddConstants({0.0f});
      m_CurveSlots.push_back({.name = name, .slot = slot, .pose = pose});
      return slot;
   }

   // Adds constants in consecutive slots, and returns the first's.
   uint32_t AddConstants(const std::initializer_list<float> values) {
      const uint32_t slot = m_FirstConstant + static_cast<uint32_t>(m_Constants.size());
      m_Constants.insert(m_Constants.end(), values);
      return slot;
   }

   // The index among a state machine's states of the state node, if it is one.
   static std::optional<uint32_t> FindState(const std::span<const Node* const> stateNodes, const NodeId id) {
      const auto found = std::ranges::find(stateNodes, id, &Node::id);
      if (found == stateNodes.end()) {
         return std::nullopt;
      }
      return static_cast<uint32_t>(found - stateNodes.begin());
   }

   uint32_t AddNode(AnimationGraphNode node) {
      m_Nodes.push_back(std::move(node));
      return static_cast<uint32_t>(m_Nodes.size() - 1);
   }

   // A Blend Space 1D or 2D: its samples' poses compiled as any node's inputs are, and their
   // positions checked and, in one dimension, sorted, as the runtime finds a point's
   // neighbours by searching the sorted positions.
   uint32_t CompileBlendSpace(Scope& scope, const Node& node, const NodeDescription& description, AnimationGraphNode compiled) {
      const bool isTwoDimensional = node.type == BlendSpace2DNodeType;
      const PinDescription& list = *description.FindPin("samples");
      const FieldDescription& samples = description.fields[*list.listField];
      const void* properties = description.GetProperties(node.properties);
      const std::size_t count = samples.GetListSize(properties);
      if (count == 0) {
         Error(scope, node.id, {}, "A blend space needs at least one sample to blend: add one on the node");
         return 0;
      }

      const auto findField = [&](const std::string_view name) -> const FieldDescription& {
         return *std::ranges::find(samples.elementFields, name, &FieldDescription::name);
      };
      const FieldDescription& xField = findField("x");
      const FieldDescription* yField = isTwoDimensional ? &findField("y") : nullptr;
      const FieldDescription& syncField = findField("isSynchronised");

      AnimationBlendSpace blendSpace;
      // Whether each sample, in the order authored, shares a sync group's time.
      std::vector<bool> isSynchronised;
      for (std::size_t i = 0; i < count; ++i) {
         const void* sample = samples.GetListElement(properties, i);
         const float x = xField.Get<float>(sample);
         const float y = yField != nullptr ? yField->Get<float>(sample) : 0.0f;
         if (!std::isfinite(x) || !std::isfinite(y)) {
            Error(scope, node.id, MakeListPinName(list.name, i), std::format("Sample {} is not at a finite position", i));
            return 0;
         }
         for (std::size_t other = 0; other < i; ++other) {
            const void* otherSample = samples.GetListElement(properties, other);
            const bool isSame = xField.Get<float>(otherSample) == x && (yField == nullptr || yField->Get<float>(otherSample) == y);
            if (isSame) {
               Error(scope, node.id, MakeListPinName(list.name, i), std::format("Samples {} and {} are at the same position, so neither could be blended on its own: move one", other, i));
               return 0;
            }
         }
         // Validation has checked that every sample's pose is linked, since it is required.
         blendSpace.inputs.push_back(CompilePose(scope, *FindLinkedNode(scope, node.id, MakeListPinName(list.name, i)), compiled.isAdditive));
         if (isTwoDimensional) {
            blendSpace.points.push_back({x, y});
         } else {
            blendSpace.positions.push_back(x);
         }
         isSynchronised.push_back(syncField.Get<bool>(sample));
      }
      if (!isTwoDimensional) {
         std::vector<std::size_t> order(count);
         std::iota(order.begin(), order.end(), std::size_t{0});
         std::ranges::sort(order, {}, [&](const std::size_t i) {
            return blendSpace.positions[i];
         });
         AnimationBlendSpace sorted;
         std::vector<bool> sortedIsSynchronised;
         for (const std::size_t i : order) {
            sorted.inputs.push_back(blendSpace.inputs[i]);
            sorted.positions.push_back(blendSpace.positions[i]);
            sortedIsSynchronised.push_back(isSynchronised[i]);
         }
         blendSpace = std::move(sorted);
         isSynchronised = std::move(sortedIsSynchronised);
      }
      for (uint32_t i = 0; i < count; ++i) {
         if (!isSynchronised[i]) {
            blendSpace.unsynchronised.push_back(i);
         }
      }

      compiled.kind = AnimationNodeKind::BlendSpace;
      compiled.value = CompileValue(scope, node, description, "x");
      if (isTwoDimensional) {
         blendSpace.y = CompileValue(scope, node, description, "y");
      }
      compiled.sync = CompileValue(scope, node, description, "isSynchronised");
      compiled.state = m_StateCount++;
      compiled.blendSpace = static_cast<uint32_t>(m_BlendSpaces.size());
      m_BlendSpaces.push_back(std::move(blendSpace));
      compiled.isLooping = !m_HasFailed && AllSynchronisedPlayClipsLoop(compiled);
      return AddNode(std::move(compiled));
   }

   // A State Machine: its states are found in its child graph, each state's pose compiled as one
   // of the node's inputs, and the links between them turned into transitions, each state's in
   // the order they are tried, followed by the Entry node's choices of the state to start in.
   uint32_t CompileStateMachine(Scope& scope, const Node& node, AnimationGraphNode compiled) {
      // Validation has checked that the node has its child graph.
      Scope states{.graph = *node.FindChild("states"), .path = scope.MakePath(node.id)};

      std::vector<const Node*> stateNodes;
      std::vector<const Node*> entries;
      std::vector<const Node*> exits;
      std::vector<const Node*> anyStates;
      for (const Node& child : states.graph.GetNodes()) {
         if (child.type == StateNodeType || child.type == ClipStateNodeType) {
            stateNodes.push_back(&child);
         } else if (child.type == EntryNodeType) {
            entries.push_back(&child);
         } else if (child.type == ExitNodeType) {
            exits.push_back(&child);
         } else if (child.type == AnyStateNodeType) {
            anyStates.push_back(&child);
         }
      }
      if (stateNodes.empty()) {
         Error(scope, node.id, {}, "A state machine needs at least one state: open it and add one");
         return 0;
      }
      if (entries.size() != 1) {
         Error(scope, node.id, {}, entries.empty() ? "A state machine needs an Entry node, linked to the state it starts in" : "A state machine can have only one Entry node");
         return 0;
      }
      states.reached.insert(entries.front()->id);
      // An Exit is used if a transition leads to it. One that none does is reported as unused.
      for (const Node* exit : exits) {
         if (std::ranges::contains(states.graph.GetLinks(), exit->id, [](const Link& link) {
                return link.to.node;
             })) {
            states.reached.insert(exit->id);
         }
      }
      // Likewise, an Any State is used if a transition leaves it.
      for (const Node* anyState : anyStates) {
         if (std::ranges::contains(states.graph.GetLinks(), anyState->id, [](const Link& link) {
                return link.from.node;
             })) {
            states.reached.insert(anyState->id);
         }
      }
      AnimationStateMachine machine;

      for (const Node* stateNode : stateNodes) {
         states.reached.insert(stateNode->id);
         AnimationMachineState& state = machine.states.emplace_back();
         state.source = states.MakePath(stateNode->id);
         state.node = CompileState(states, *stateNode, compiled.isAdditive);
         if (stateNode->type == StateNodeType) {
            state.name = std::any_cast<const StateNode&>(stateNode->properties).Name;
         } else {
            state.name = std::any_cast<const ClipStateNode&>(stateNode->properties).Name;
         }
      }
      for (uint32_t i = 0; i < machine.states.size(); ++i) {
         const std::vector<Outgoing> outgoing = CollectTransitions(states, stateNodes, exits, std::span(&stateNodes[i], 1));
         AnimationMachineState& state = machine.states[i];
         state.firstTransition = static_cast<uint32_t>(machine.transitions.size());
         state.transitionCount = static_cast<uint32_t>(outgoing.size());
         CompileTransitions(states, outgoing, std::format("'{}'", state.name), machine);
      }
      const std::vector<Outgoing> fromAnyState = CollectTransitions(states, stateNodes, exits, anyStates);
      machine.firstAnyStateTransition = static_cast<uint32_t>(machine.transitions.size());
      machine.anyStateTransitionCount = static_cast<uint32_t>(fromAnyState.size());
      CompileTransitions(states, fromAnyState, "any state", machine);
      if (!CompileEntry(states, *entries.front(), stateNodes, exits, machine)) {
         return 0;
      }
      WarnAboutUnreachableStates(states, stateNodes, machine);
      WarnAboutUnusedNodes(states, "Not used by any state, so it does nothing");

      compiled.kind = AnimationNodeKind::StateMachine;
      compiled.stateMachine = static_cast<uint32_t>(m_StateMachines.size());
      m_StateMachines.push_back(std::move(machine));
      return AddNode(std::move(compiled));
   }

   // A state's pose: a Clip State's is a Play Clip, made from the state's own properties, and a
   // State's is whatever is linked into the output of its graph.
   uint32_t CompileState(Scope& states, const Node& stateNode, const bool isAdditive) {
      const NodeDescription& description = *m_Registry.FindNode(stateNode.type);
      if (stateNode.type == ClipStateNodeType) {
         const auto& properties = std::any_cast<const ClipStateNode&>(stateNode.properties);
         AnimationGraphNode compiled{.kind = AnimationNodeKind::PlayClip, .state = m_StateCount++, .isLooping = properties.IsLooping, .isAdditive = isAdditive, .source = states.MakePath(stateNode.id)};
         compiled.clip = CompileClip(states, stateNode, description);
         compiled.value = CompileValue(states, stateNode, description, "speed");
         compiled.mirror = CompileFlag(states, stateNode, description, "isMirrored");
         return AddNode(std::move(compiled));
      }

      // Validation has checked that the State has its child graph, with an output node.
      Scope pose{.graph = *stateNode.FindChild("pose"), .path = states.MakePath(stateNode.id)};
      const Node* output = nullptr;
      for (const Node& node : pose.graph.GetNodes()) {
         if (node.type == InterfaceOutputNodeType) {
            output = &node;
         } else if (node.type == OutputPoseNodeType) {
            Error(pose, node.id, {}, "A state's pose goes to its graph's output, not to an Output Pose node, which is for the whole graph: remove this one");
         }
      }
      const Node* linked = output != nullptr ? FindLinkedNode(pose, output->id, "pose") : nullptr;
      if (linked == nullptr) {
         Error(states, stateNode.id, {}, "Open the state and link the pose it plays to its graph's output");
         return 0;
      }
      pose.reached.insert(output->id);
      const uint32_t root = CompilePose(pose, *linked, isAdditive);
      WarnAboutUnusedNodes(pose, "Not connected to the state's output, so it does nothing");
      return root;
   }

   // A link's target: a state, by its index, or ExitStateTarget for an Exit node. Empty for
   // anything else, which validation does not let a transition reach.
   static std::optional<uint32_t> FindTarget(const std::span<const Node* const> stateNodes, const std::span<const Node* const> exits, const NodeId id) {
      if (const std::optional<uint32_t> state = FindState(stateNodes, id)) {
         return state;
      }
      if (std::ranges::contains(exits, id, &Node::id)) {
         return ExitStateTarget;
      }
      return std::nullopt;
   }

   static std::string GetTargetName(const AnimationStateMachine& machine, const uint32_t target) {
      return target == ExitStateTarget ? "Exit" : machine.states[target].name;
   }

   // A link out of a state or an Any State: a transition, before it is compiled.
   struct Outgoing {
      const Node* from = nullptr;
      uint32_t target = 0;
      AnimationTransition properties;
   };

   // The links out of the nodes from (a state, or every Any State), sorted by priority and
   // otherwise in the order they were made (the order of the graph's links).
   std::vector<Outgoing> CollectTransitions(const Scope& states, const std::span<const Node* const> stateNodes, const std::span<const Node* const> exits, const std::span<const Node* const> from) {
      std::vector<Outgoing> outgoing;
      for (const Link& link : states.graph.GetLinks()) {
         const auto source = std::ranges::find(from, link.from.node, &Node::id);
         if (source == from.end()) {
            continue;
         }
         // Validation has checked that the link joins pins of the same type, and only states
         // and Exits have transition inputs.
         const std::optional<uint32_t> target = FindTarget(stateNodes, exits, link.to.node);
         if (!target) {
            continue;
         }
         if (*target != ExitStateTarget && stateNodes[*target] == *source) {
            Error(states, (*source)->id, "out", "A state cannot transition to itself, as it cannot be played twice at once");
            continue;
         }
         const auto* properties = std::any_cast<AnimationTransition>(&link.properties);
         outgoing.push_back({.from = *source, .target = *target, .properties = properties != nullptr ? *properties : AnimationTransition{}});
      }
      std::ranges::stable_sort(outgoing, {}, [](const Outgoing& transition) {
         return transition.properties.Priority;
      });
      return outgoing;
   }

   // Appends the transitions to the machine's, each with its conditions. leaving names what they
   // leave, for errors.
   void CompileTransitions(const Scope& states, const std::span<const Outgoing> outgoing, const std::string_view leaving, AnimationStateMachine& machine) {
      for (const Outgoing& transition : outgoing) {
         const std::string where = std::format("The transition to '{}'", GetTargetName(machine, transition.target));
         const AnimationTransition& properties = transition.properties;
         if (properties.ConditionGroups.empty() && !properties.IsAtEnd) {
            Error(states, transition.from->id, "out", std::format("{} has no conditions and is not At End, so it would fire as soon as {} was entered: give it a condition", where, leaving));
         }
         if (!std::isfinite(properties.Duration) || properties.Duration < 0.0f) {
            Error(states, transition.from->id, "out", std::format("{} needs a duration of 0 seconds or more", where));
         }
         machine.transitions.push_back(AnimationStateTransition{
            .target = transition.target,
            .duration = std::max(properties.Duration, 0.0f),
            .blend = properties.Blend,
            .isSynchronised = properties.IsSynchronised,
            .isAtEnd = properties.IsAtEnd,
            .isInterruptible = properties.IsInterruptible,
         });
         CompileConditionGroups(states, *transition.from, "out", where, properties, machine);
      }
   }

   // The Entry node's links. The one without conditions names the state the machine starts in
   // by default, and the others are its choices, tried before it in the order transitions are
   // (by priority, then as made), each naming the state to start in when a group of its
   // conditions holds. Returns whether they can be used: when not, the errors have been
   // reported.
   bool CompileEntry(const Scope& states, const Node& entryNode, const std::span<const Node* const> stateNodes, const std::span<const Node* const> exits, AnimationStateMachine& machine) {
      struct Choice {
         uint32_t target = 0;
         AnimationTransition properties;
      };
      std::vector<Choice> choices;
      std::optional<uint32_t> fallback;
      bool isValid = true;
      for (const Link& link : states.graph.GetLinks()) {
         if (link.from.node != entryNode.id) {
            continue;
         }
         const std::optional<uint32_t> target = FindTarget(stateNodes, exits, link.to.node);
         if (!target) {
            continue;
         }
         if (*target == ExitStateTarget) {
            Error(states, entryNode.id, "start", "The Entry node cannot lead straight to an Exit, as the machine would have nothing to play: link it to a state");
            isValid = false;
            continue;
         }
         const auto* properties = std::any_cast<AnimationTransition>(&link.properties);
         Choice choice{.target = *target, .properties = properties != nullptr ? *properties : AnimationTransition{}};
         if (!choice.properties.ConditionGroups.empty()) {
            choices.push_back(std::move(choice));
         } else if (fallback) {
            Error(states, entryNode.id, "start", "Only one of the Entry node's links can be without conditions: the state the machine starts in when no other's hold. Give the others conditions");
            isValid = false;
         } else {
            fallback = choice.target;
         }
      }
      if (!fallback) {
         Error(states, entryNode.id, "start", choices.empty() ? "Link the Entry node to the state the machine starts in" : "Leave one of the Entry node's links without conditions, to name the state the machine starts in when no other's hold");
         return false;
      }
      machine.entry = *fallback;

      std::ranges::stable_sort(choices, {}, [](const Choice& choice) {
         return choice.properties.Priority;
      });
      machine.firstEntryTransition = static_cast<uint32_t>(machine.transitions.size());
      machine.entryTransitionCount = static_cast<uint32_t>(choices.size());
      for (const Choice& choice : choices) {
         machine.transitions.push_back(AnimationStateTransition{.target = choice.target});
         CompileConditionGroups(states, entryNode, "start", std::format("The Entry node's link to '{}'", machine.states[choice.target].name), choice.properties, machine);
      }
      return isValid;
   }

   // The condition groups of the machine's last transition, appended to the machine's groups and
   // conditions. Errors are reported on the pin the link leaves from, and say which link it is.
   void CompileConditionGroups(const Scope& states, const Node& from, const std::string_view pin, const std::string_view where, const AnimationTransition& properties, AnimationStateMachine& machine) {
      AnimationStateTransition& compiled = machine.transitions.back();
      compiled.firstGroup = static_cast<uint32_t>(machine.groups.size());
      compiled.groupCount = 0;
      for (std::size_t g = 0; g < properties.ConditionGroups.size(); ++g) {
         const std::vector<TransitionCondition>& conditions = properties.ConditionGroups[g].Conditions;
         if (conditions.empty()) {
            Error(states, from.id, std::string(pin), std::format("{} has a condition group ({}) with no conditions, which would always hold: give it a condition or remove it", where, g + 1));
            continue;
         }
         AnimationConditionGroup group{.firstCondition = static_cast<uint32_t>(machine.conditions.size())};
         for (const TransitionCondition& condition : conditions) {
            if (const std::optional<AnimationTransitionCondition> resolved = CompileCondition(states, from, pin, where, condition)) {
               machine.conditions.push_back(*resolved);
               ++group.conditionCount;
            }
         }
         // A group whose conditions were all refused has been reported, and is left out
         // rather than kept empty, which would make it always hold.
         if (group.conditionCount > 0) {
            machine.groups.push_back(group);
            ++compiled.groupCount;
         }
      }
   }

   // A condition, with its graph input resolved to the input's value slot.
   std::optional<AnimationTransitionCondition> CompileCondition(const Scope& states, const Node& from, const std::string_view pin, const std::string_view where, const TransitionCondition& condition) {
      if (condition.Input.empty()) {
         Error(states, from.id, std::string(pin), std::format("{} has a condition that tests no graph input: choose one", where));
         return std::nullopt;
      }
      const auto input = std::ranges::find(m_Inputs, condition.Input, &AnimationGraphInput::name);
      if (input == m_Inputs.end()) {
         Error(states, from.id, std::string(pin), std::format("{} tests '{}', which is not a Float, Bool or trigger graph input", where, condition.Input));
         return std::nullopt;
      }
      if (!CanTest(input->type, condition.Test)) {
         const char* advice = input->type == AnimationValueType::Float ? "a Float can only be compared, by Greater or Less" : input->type == AnimationValueType::Trigger ? "a trigger can only be tested by Is True"
                                                                                                                                                                         : "a Bool can only be tested by Is True or Is False";
         Error(states, from.id, std::string(pin), std::format("{} tests '{}' in a way it cannot be tested: {}", where, condition.Input, advice));
         return std::nullopt;
      }
      return AnimationTransitionCondition{.value = static_cast<uint32_t>(input - m_Inputs.begin()), .test = condition.Test, .threshold = condition.Value};
   }

   // States that no chain of transitions from the Entry node, by any of its links, leads to can
   // never play. Any State's transitions can fire from whichever state the machine starts in,
   // so the states they lead to can always be reached.
   void WarnAboutUnreachableStates(const Scope& states, const std::span<const Node* const> stateNodes, const AnimationStateMachine& machine) {
      std::vector<bool> isReachable(machine.states.size(), false);
      std::vector<uint32_t> toVisit;
      const auto visit = [&](const uint32_t target) {
         if (target != ExitStateTarget && !isReachable[target]) {
            isReachable[target] = true;
            toVisit.push_back(target);
         }
      };
      visit(machine.entry);
      for (uint32_t i = 0; i < machine.entryTransitionCount; ++i) {
         visit(machine.transitions[machine.firstEntryTransition + i].target);
      }
      for (uint32_t i = 0; i < machine.anyStateTransitionCount; ++i) {
         visit(machine.transitions[machine.firstAnyStateTransition + i].target);
      }
      while (!toVisit.empty()) {
         const AnimationMachineState& state = machine.states[toVisit.back()];
         toVisit.pop_back();
         for (uint32_t i = 0; i < state.transitionCount; ++i) {
            visit(machine.transitions[state.firstTransition + i].target);
         }
      }
      for (std::size_t i = 0; i < isReachable.size(); ++i) {
         if (!isReachable[i]) {
            Report(DiagnosticSeverity::Warning, states, stateNodes[i]->id, {}, "No transitions lead here from the Entry node, so it never plays");
         }
      }
   }

   // Whether every Play Clip that would share a sync group's time below a compiled node loops:
   // those beneath a Blend Space's synchronised samples, but only the base's beneath a Layered
   // Blend, Additive or One Shot, whose second input keeps its own time (see AnimationNodes.h). A
   // State Machine keeps time of its own, so none beneath it shares the group's.
   bool AllPlayClipsLoop(const uint32_t index) const {
      const AnimationGraphNode& node = m_Nodes[index];
      switch (node.kind) {
         case AnimationNodeKind::PlayClip:
            return node.isLooping;
         case AnimationNodeKind::BlendSpace:
            return AllSynchronisedPlayClipsLoop(node);
         case AnimationNodeKind::LayeredBlend:
         case AnimationNodeKind::Additive:
         case AnimationNodeKind::OneShot:
         case AnimationNodeKind::IK:
            return AllPlayClipsLoop(node.inputs[0]);
         default:
            return true;
      }
   }

   bool AllSynchronisedPlayClipsLoop(const AnimationGraphNode& blendSpaceNode) const {
      const AnimationBlendSpace& blendSpace = m_BlendSpaces[blendSpaceNode.blendSpace];
      for (uint32_t i = 0; i < blendSpace.inputs.size(); ++i) {
         if (blendSpace.IsSynchronised(i) && !AllPlayClipsLoop(blendSpace.inputs[i])) {
            return false;
         }
      }
      return true;
   }

   // The mask slot of a Layered Blend's or Additive's bone mask, or NoBoneMask if it has none.
   // Nodes that choose the same mask share a slot. Whether the asset is a bone mask at all is
   // checked when it is loaded, as nothing here knows what type of asset an id names.
   uint32_t CompileMask(const Node& node, const NodeDescription& description) {
      const FieldDescription& field = *description.FindField("mask");
      const AssetId mask = field.Get<AssetId>(description.GetProperties(node.properties));
      if (mask.IsNull()) {
         return NoBoneMask;
      }
      const auto existing = std::ranges::find(m_Masks, mask);
      if (existing != m_Masks.end()) {
         return static_cast<uint32_t>(existing - m_Masks.begin());
      }
      m_Masks.push_back(mask);
      return static_cast<uint32_t>(m_Masks.size() - 1);
   }

   // The graph input whose node is linked into an input pin, given how the pin's value was
   // resolved. Null if the pin is not linked, or, reporting an error, if it is linked to
   // something else.
   const GraphInputNode* FindLinkedGraphInput(Scope& scope, const Node& node, const PinSource& source, const std::string_view pinName) {
      if (!source.IsLinked()) {
         return nullptr;
      }
      const Node& from = *scope.graph.FindNode(source.link->from.node);
      scope.reached.insert(from.id);
      if (from.type != GraphInputNodeType) {
         // Graph inputs are the only other nodes that give Floats, Bools and clips: Curve nodes and
         // Target Transforms are dealt with before asking here.
         Error(scope, node.id, std::string(pinName), std::format("The animation graph compiler cannot take a value from a '{}' node", from.type));
         return nullptr;
      }
      return &std::any_cast<const GraphInputNode&>(from.properties);
   }

   // The clip slot a Play Clip, Sample Clip or Clip State plays: a clip input's, if one is
   // linked into its clip, or else that of the clip chosen on the node. Nodes that choose the
   // same clip share a slot.
   uint32_t CompileClip(Scope& scope, const Node& node, const NodeDescription& description) {
      const PinSource source = ResolveInput(scope.graph, node.id, description, *description.FindPin("clip"));
      if (source.IsLinked()) {
         const GraphInputNode* input = FindLinkedGraphInput(scope, node, source, "clip");
         if (input == nullptr) {
            return 0;
         }
         const auto index = std::ranges::find(m_ClipInputs, input->Input);
         // Validation has checked that the graph input exists and is of the pin's type.
         PKZL_CORE_ASSERT(index != m_ClipInputs.end());
         return static_cast<uint32_t>(index - m_ClipInputs.begin());
      }

      PKZL_CORE_ASSERT(source.IsInline());
      const AssetId clip = source.field->Get<AssetId>(description.GetProperties(node.properties));
      if (clip.IsNull()) {
         Error(scope, node.id, "clip", "Choose a clip for the node to play: drag one onto it from the asset browser, or link a clip graph input to it");
         return 0;
      }
      // Only clips chosen on nodes share slots. A clip input's slot is its own, even if its
      // default is the same clip, since the input may be given another.
      const auto chosen = m_Clips.begin() + static_cast<std::ptrdiff_t>(m_ClipInputs.size());
      const auto existing = std::find(chosen, m_Clips.end(), clip);
      if (existing != m_Clips.end()) {
         return static_cast<uint32_t>(existing - m_Clips.begin());
      }
      m_Clips.push_back(clip);
      return static_cast<uint32_t>(m_Clips.size() - 1);
   }

   // The slot an input reads its value from: a graph input's or a curve's, if a node of either is
   // linked into it, or else a constant's, holding the value written on the node (a Bool as 1 or 0).
   // Resolved here, once, so that playing the graph only ever reads slots.
   //
   // curvePose is the node whose pose a curve is read from, for the weight of a node that builds on
   // that pose (see AnimationCurveSlot).
   uint32_t CompileValue(Scope& scope, const Node& node, const NodeDescription& description, const std::string_view pinName, const uint32_t curvePose = NoAnimationNode) {
      const PinDescription& pin = *description.FindPin(pinName);
      const PinSource source = ResolveInput(scope.graph, node.id, description, pin);
      if (source.IsLinked()) {
         if (const Node& from = *scope.graph.FindNode(source.link->from.node); from.type == CurveNodeType) {
            return CompileCurve(scope, from, curvePose);
         }
         const GraphInputNode* input = FindLinkedGraphInput(scope, node, source, pinName);
         if (input == nullptr) {
            return 0;
         }
         const auto index = std::ranges::find(m_Inputs, input->Input, &AnimationGraphInput::name);
         // Validation has checked that the graph input exists and is of the pin's type.
         PKZL_CORE_ASSERT(index != m_Inputs.end());
         return static_cast<uint32_t>(index - m_Inputs.begin());
      }
      // Every value input of the animation nodes is bound to a Float or Bool field.
      PKZL_CORE_ASSERT(source.IsInline());
      const void* properties = description.GetProperties(node.properties);
      if (source.field->type == FieldType::Bool) {
         return AddConstants({source.field->Get<bool>(properties) ? 1.0f : 0.0f});
      }
      return AddConstants({source.field->Get<float>(properties)});
   }

   // A Bool input that is usually off, as CompileValue compiles it, except that one left off on
   // the node takes no slot: NoAnimationValue.
   uint32_t CompileFlag(Scope& scope, const Node& node, const NodeDescription& description, const std::string_view pinName) {
      const PinDescription& pin = *description.FindPin(pinName);
      const PinSource source = ResolveInput(scope.graph, node.id, description, pin);
      if (source.IsInline() && !source.field->Get<bool>(description.GetProperties(node.properties))) {
         return NoAnimationValue;
      }
      return CompileValue(scope, node, description, pinName);
   }

   void WarnAboutUnusedNodes(const Scope& scope, const std::string_view message) {
      for (const Node& node : scope.graph.GetNodes()) {
         if (!scope.reached.contains(node.id)) {
            Report(DiagnosticSeverity::Warning, scope, node.id, {}, std::string(message));
         }
      }
   }

   const Graph& m_Graph;
   const NodeRegistry& m_Registry;
   std::vector<Diagnostic>& m_Diagnostics;
   bool m_HasFailed = false;

   std::vector<AnimationGraphNode> m_Nodes;
   std::vector<AssetId> m_Clips;
   std::vector<AnimationGraphInput> m_Inputs;
   std::vector<float> m_Constants;
   std::vector<std::string> m_ClipInputs;
   std::vector<AssetId> m_Masks;
   std::vector<AnimationBlendSpace> m_BlendSpaces;
   std::vector<AnimationStateMachine> m_StateMachines;
   std::vector<AnimationIK> m_IKs;
   std::vector<std::string> m_TargetInputs;
   std::vector<AnimationVectorInput> m_VectorInputs;
   std::vector<AnimationTargetTransform> m_TargetTransforms;
   std::vector<AnimationCurveSlot> m_CurveSlots;
   std::vector<AnimationOneShot> m_OneShots;
   // The Target Transform nodes compiled so far, by the graph they are in and their id there.
   std::map<std::pair<const Graph*, NodeId>, uint32_t> m_TargetTransformIndices;
   // The first constant's slot, after the graph inputs'.
   uint32_t m_FirstConstant = 0;
   uint32_t m_StateCount = 0;
};

}


std::optional<CompiledAnimationGraph>
CompileAnimationGraph(const Graph& graph, const NodeRegistry& registry, std::vector<Diagnostic>& diagnostics) {
   const std::vector<Diagnostic> validation = ValidateGraph(graph, registry);
   diagnostics.insert(diagnostics.end(), validation.begin(), validation.end());
   if (HasErrors(validation)) {
      return std::nullopt;
   }
   if (graph.GetKind() != AnimationGraphKind) {
      diagnostics.push_back({.message = std::format("Only '{}' graphs can be compiled as animation graphs, not '{}'", AnimationGraphKind, graph.GetKind())});
      return std::nullopt;
   }
   return Compiler(graph, registry, diagnostics).Compile();
}

}
