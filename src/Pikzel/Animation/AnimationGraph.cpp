#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Graph/GraphAlgorithms.h"
#include "Pikzel/Graph/GraphValidation.h"
#include "Pikzel/Graph/NodeRegistry.h"

#include <algorithm>
#include <any>
#include <cassert>
#include <cmath>
#include <format>
#include <numeric>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace Pikzel {

namespace {

// Checks a blend space's samples (see the constructor), and works out its triangulation.
void PrepareBlendSpace(const uint32_t index, AnimationBlendSpace& blendSpace) {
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
void CheckUnsynchronisedSamples(const uint32_t index, const AnimationBlendSpace& blendSpace) {
   const std::vector<uint32_t>& samples = blendSpace.unsynchronised;
   for (std::size_t i = 0; i < samples.size(); ++i) {
      if (samples[i] >= blendSpace.inputs.size() || (i > 0 && !(samples[i - 1] < samples[i]))) {
         throw std::invalid_argument(std::format("Blend space {} of an animation graph has unsynchronised samples that are not its samples, sorted and apart", index));
      }
   }
}

}


bool AnimationBlendSpace::IsTwoDimensional() const {
   return !points.empty();
}


bool AnimationBlendSpace::IsSynchronised(const uint32_t sample) const {
   return !std::ranges::binary_search(unsynchronised, sample);
}


CompiledAnimationGraph::CompiledAnimationGraph(std::vector<AnimationGraphNode> nodes, const uint32_t root, std::vector<AssetId> clips, std::vector<AnimationGraphInput> inputs, std::vector<float> constants, std::vector<std::string> clipInputs, std::vector<AssetId> masks, std::vector<AnimationBlendSpace> blendSpaces)
: m_Nodes(std::move(nodes))
, m_Root(root)
, m_Clips(std::move(clips))
, m_Inputs(std::move(inputs))
, m_Constants(std::move(constants))
, m_ClipInputs(std::move(clipInputs))
, m_Masks(std::move(masks))
, m_BlendSpaces(std::move(blendSpaces)) {
   if (m_Nodes.empty() ? m_Root != NoAnimationNode : m_Root >= m_Nodes.size()) {
      throw std::invalid_argument(std::format("The root of an animation graph of {} nodes cannot be node {}", m_Nodes.size(), m_Root));
   }
   if (m_ClipInputs.size() > m_Clips.size()) {
      throw std::invalid_argument(std::format("An animation graph of {} clips cannot have {} clip inputs", m_Clips.size(), m_ClipInputs.size()));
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
   };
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
   for (uint32_t i = 0; i < m_Nodes.size(); ++i) {
      const AnimationGraphNode& node = m_Nodes[i];
      checkSlot(i, node.value, AnimationValueType::Float);
      switch (node.kind) {
         case AnimationNodeKind::PlayClip:
         case AnimationNodeKind::SampleClip:
            if (node.clip >= m_Clips.size()) {
               throw std::invalid_argument(std::format("Node {} of an animation graph plays clip {}, but there are only {}", i, node.clip, m_Clips.size()));
            }
            if (node.kind == AnimationNodeKind::PlayClip) {
               m_StateCount = std::max(m_StateCount, node.state + 1);
            }
            break;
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


std::span<const AnimationGraphNode> CompiledAnimationGraph::GetNodes() const {
   return m_Nodes;
}


uint32_t CompiledAnimationGraph::GetRoot() const {
   return m_Root;
}


std::span<const AssetId> CompiledAnimationGraph::GetClips() const {
   return m_Clips;
}


std::span<const AnimationGraphInput> CompiledAnimationGraph::GetInputs() const {
   return m_Inputs;
}


std::span<const float> CompiledAnimationGraph::GetConstants() const {
   return m_Constants;
}


std::span<const std::string> CompiledAnimationGraph::GetClipInputs() const {
   return m_ClipInputs;
}


std::span<const AssetId> CompiledAnimationGraph::GetMasks() const {
   return m_Masks;
}


std::span<const AnimationBlendSpace> CompiledAnimationGraph::GetBlendSpaces() const {
   return m_BlendSpaces;
}


std::optional<uint32_t> CompiledAnimationGraph::FindInput(const std::string_view name) const {
   const auto input = std::ranges::find(m_Inputs, name, &AnimationGraphInput::name);
   if (input == m_Inputs.end()) {
      return std::nullopt;
   }
   return static_cast<uint32_t>(input - m_Inputs.begin());
}


std::optional<uint32_t> CompiledAnimationGraph::FindClipInput(const std::string_view name) const {
   const auto input = std::ranges::find(m_ClipInputs, name);
   if (input == m_ClipInputs.end()) {
      return std::nullopt;
   }
   return static_cast<uint32_t>(input - m_ClipInputs.begin());
}


uint32_t CompiledAnimationGraph::GetValueCount() const {
   return static_cast<uint32_t>(m_Inputs.size() + m_Constants.size());
}


uint32_t CompiledAnimationGraph::GetStateCount() const {
   return m_StateCount;
}


uint32_t CompiledAnimationGraph::GetPoseBufferCount() const {
   return m_PoseBufferCount;
}


namespace {

// Compiles one graph. The parts of the compiled graph are built up here, and put together at the
// end, once everything has been checked.
//
// The constants' slots come after the graph inputs', and the number of graph inputs is known before
// any node is compiled, so a constant's slot is final as soon as it is made: there is no second
// pass to renumber slots, as the math compiler needs. Clip slots work the same way: the clip
// inputs' first, then the clips chosen on nodes.
class Compiler {
public:
   Compiler(const Graph& graph, const NodeRegistry& registry, std::vector<Diagnostic>& diagnostics)
   : m_Graph(graph)
   , m_Registry(registry)
   , m_Diagnostics(diagnostics) {}

   std::optional<CompiledAnimationGraph> Compile() {
      // Every graph input gets a slot: a value slot for a Float or Bool, a clip slot for a clip.
      // Animation graphs allow no other types (see RegisterAnimationNodes), and validation
      // reports any other, so the checks are guards.
      for (const GraphInput& input : m_Graph.GetInputs()) {
         if (input.type == GetFieldTypeName(FieldType::Float)) {
            const float* defaultValue = std::any_cast<float>(&input.defaultValue);
            m_Inputs.push_back({.name = input.name, .defaultValue = defaultValue != nullptr ? *defaultValue : 0.0f, .min = input.min, .max = input.max, .unit = input.unit});
         } else if (input.type == GetFieldTypeName(FieldType::Bool)) {
            const bool* defaultValue = std::any_cast<bool>(&input.defaultValue);
            m_Inputs.push_back({.name = input.name, .type = AnimationValueType::Bool, .defaultValue = defaultValue != nullptr && *defaultValue ? 1.0f : 0.0f});
         } else if (input.type == ClipPinType) {
            // A clip input may have no default: gameplay is then expected to give it one, and
            // until it does, the nodes playing it show the rest pose.
            const AssetId* defaultClip = std::any_cast<AssetId>(&input.defaultValue);
            m_ClipInputs.push_back(input.name);
            m_Clips.push_back(defaultClip != nullptr ? *defaultClip : AssetId{});
         }
      }

      std::optional<NodeId> output;
      for (const Node& node : m_Graph.GetNodes()) {
         if (node.type != OutputPoseNodeType) {
            continue;
         }
         if (output) {
            Error(node.id, {}, "An animation graph can have only one Output Pose node");
            return std::nullopt;
         }
         output = node.id;
      }
      if (!output) {
         Error({}, {}, "An animation graph needs an Output Pose node");
         return std::nullopt;
      }

      // Validation has checked that the output's pose is linked, since it is required. The
      // output is a full pose, not an additive one.
      const uint32_t root = CompilePose(*FindLinkedNode(*output, "pose"), false);
      if (m_HasFailed) {
         return std::nullopt;
      }
      WarnAboutUnusedNodes(*output);
      return CompiledAnimationGraph(std::move(m_Nodes), root, std::move(m_Clips), std::move(m_Inputs), std::move(m_Constants), std::move(m_ClipInputs), std::move(m_Masks), std::move(m_BlendSpaces));
   }

private:
   void Report(const DiagnosticSeverity severity, const NodeId node, std::string pin, std::string message) {
      m_Diagnostics.push_back({
         .severity = severity,
         .path = node == NodeId::Invalid ? std::vector<NodeId>{} : std::vector<NodeId>{node},
         .pin = std::move(pin),
         .message = std::move(message),
      });
   }

   void Error(const NodeId node, std::string pin, std::string message) {
      Report(DiagnosticSeverity::Error, node, std::move(pin), std::move(message));
      m_HasFailed = true;
   }

   // The node linked into the input pin of node, if any.
   const Node* FindLinkedNode(const NodeId node, const std::string_view pin) const {
      for (const Link& link : m_Graph.GetLinks()) {
         if (link.to.node == node && link.to.pin == pin) {
            return m_Graph.FindNode(link.from.node);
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
   // kind the node's own pose is, as is an Additive's base, and an Additive's additive input is
   // additive.
   uint32_t CompilePose(const Node& node, const bool isAdditive) {
      // A node reached a second time has its pose used twice, which the tree of poses does not
      // allow (see AnimationNodes.h).
      if (!m_CompiledPoses.insert(node.id).second) {
         Error(node.id, "pose", "A pose can be used only once: add another node to use the same clip again");
         return 0;
      }
      m_Reached.insert(node.id);
      const NodeDescription& description = *m_Registry.FindNode(node.type);

      AnimationGraphNode compiled{.isAdditive = isAdditive, .source = node.id};
      if (node.type == BlendSpace1DNodeType || node.type == BlendSpace2DNodeType) {
         return CompileBlendSpace(node, description, compiled);
      }
      if (node.type == LayeredBlendNodeType || node.type == AdditiveNodeType) {
         const bool isLayer = node.type == LayeredBlendNodeType;
         compiled.kind = isLayer ? AnimationNodeKind::LayeredBlend : AnimationNodeKind::Additive;
         // Validation has checked that both inputs are linked, since they are required.
         const uint32_t base = CompilePose(*FindLinkedNode(node.id, "base"), isAdditive);
         const uint32_t over = isLayer ? CompilePose(*FindLinkedNode(node.id, "layer"), isAdditive) : CompilePose(*FindLinkedNode(node.id, "additive"), true);
         compiled.inputs = {base, over};
         compiled.value = CompileValue(node, description, "weight");
         compiled.mask = CompileMask(node, description);
         m_Nodes.push_back(compiled);
         return static_cast<uint32_t>(m_Nodes.size() - 1);
      }

      std::string_view valuePin;
      if (node.type == PlayClipNodeType) {
         const auto& properties = std::any_cast<const PlayClipNode&>(node.properties);
         compiled.kind = AnimationNodeKind::PlayClip;
         compiled.isLooping = properties.IsLooping;
         compiled.state = m_StateCount++;
         valuePin = "speed";
      } else if (node.type == SampleClipNodeType) {
         compiled.kind = AnimationNodeKind::SampleClip;
         valuePin = "time";
      } else {
         Error(node.id, {}, std::format("The animation graph compiler does not know '{}' nodes", node.type));
         return 0;
      }

      compiled.clip = CompileClip(node, description);
      compiled.value = CompileValue(node, description, valuePin);

      m_Nodes.push_back(compiled);
      return static_cast<uint32_t>(m_Nodes.size() - 1);
   }

   // A Blend Space 1D or 2D: its samples' poses compiled as any node's inputs are, and their
   // positions checked and, in one dimension, sorted, as the runtime finds a point's
   // neighbours by searching the sorted positions.
   uint32_t CompileBlendSpace(const Node& node, const NodeDescription& description, AnimationGraphNode compiled) {
      const bool isTwoDimensional = node.type == BlendSpace2DNodeType;
      const PinDescription& list = *description.FindPin("samples");
      const FieldDescription& samples = description.fields[*list.listField];
      const void* properties = description.GetProperties(node.properties);
      const std::size_t count = samples.GetListSize(properties);
      if (count == 0) {
         Error(node.id, {}, "A blend space needs at least one sample to blend: add one on the node");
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
            Error(node.id, MakeListPinName(list.name, i), std::format("Sample {} is not at a finite position", i));
            return 0;
         }
         for (std::size_t other = 0; other < i; ++other) {
            const void* otherSample = samples.GetListElement(properties, other);
            const bool isSame = xField.Get<float>(otherSample) == x && (yField == nullptr || yField->Get<float>(otherSample) == y);
            if (isSame) {
               Error(node.id, MakeListPinName(list.name, i), std::format("Samples {} and {} are at the same position, so neither could be blended on its own: move one", other, i));
               return 0;
            }
         }
         // Validation has checked that every sample's pose is linked, since it is required.
         blendSpace.inputs.push_back(CompilePose(*FindLinkedNode(node.id, MakeListPinName(list.name, i)), compiled.isAdditive));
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
      compiled.value = CompileValue(node, description, "x");
      if (isTwoDimensional) {
         blendSpace.y = CompileValue(node, description, "y");
      }
      compiled.sync = CompileValue(node, description, "isSynchronised");
      compiled.state = m_StateCount++;
      compiled.blendSpace = static_cast<uint32_t>(m_BlendSpaces.size());
      m_BlendSpaces.push_back(std::move(blendSpace));
      compiled.isLooping = !m_HasFailed && AllSynchronisedPlayClipsLoop(compiled);
      m_Nodes.push_back(compiled);
      return static_cast<uint32_t>(m_Nodes.size() - 1);
   }

   // Whether every Play Clip that would share a sync group's time below a compiled node loops:
   // those beneath a Blend Space's synchronised samples, but only the base's beneath a Layered
   // Blend or Additive, whose second input keeps its own time (see AnimationNodes.h).
   bool AllPlayClipsLoop(const uint32_t index) const {
      const AnimationGraphNode& node = m_Nodes[index];
      switch (node.kind) {
         case AnimationNodeKind::PlayClip:
            return node.isLooping;
         case AnimationNodeKind::BlendSpace:
            return AllSynchronisedPlayClipsLoop(node);
         case AnimationNodeKind::LayeredBlend:
         case AnimationNodeKind::Additive:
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
   const GraphInputNode* FindLinkedGraphInput(const Node& node, const InputSource& source, const std::string_view pinName) {
      if (!source.IsLinked()) {
         return nullptr;
      }
      const Node& from = *m_Graph.FindNode(source.link->from.node);
      m_Reached.insert(from.id);
      if (from.type != GraphInputNodeType) {
         // No node computes values yet; graph inputs are the only thing that can be linked.
         Error(node.id, std::string(pinName), std::format("The animation graph compiler cannot take a value from a '{}' node", from.type));
         return nullptr;
      }
      return &std::any_cast<const GraphInputNode&>(from.properties);
   }

   // The clip slot a Play Clip or Sample Clip plays: a clip input's, if one is linked into its
   // clip, or else that of the clip chosen on the node. Nodes that choose the same clip share a
   // slot.
   uint32_t CompileClip(const Node& node, const NodeDescription& description) {
      const InputSource source = ResolveInput(m_Graph, node.id, description, *description.FindPin("clip"));
      if (source.IsLinked()) {
         const GraphInputNode* input = FindLinkedGraphInput(node, source, "clip");
         if (input == nullptr) {
            return 0;
         }
         const auto index = std::ranges::find(m_ClipInputs, input->Input);
         // Validation has checked that the graph input exists and is of the pin's type.
         assert(index != m_ClipInputs.end());
         return static_cast<uint32_t>(index - m_ClipInputs.begin());
      }

      assert(source.IsInline());
      const AssetId clip = source.field->Get<AssetId>(description.GetProperties(node.properties));
      if (clip.IsNull()) {
         Error(node.id, "clip", "Choose a clip for the node to play: drag one onto it from the asset browser, or link a clip graph input to it");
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

   // The slot an input reads its value from: a graph input's, if a graph input node is linked into
   // it, or else a constant's, holding the value written on the node (a Bool as 1 or 0).
   // Resolved here, once, so that playing the graph only ever reads slots.
   uint32_t CompileValue(const Node& node, const NodeDescription& description, const std::string_view pinName) {
      const PinDescription& pin = *description.FindPin(pinName);
      const InputSource source = ResolveInput(m_Graph, node.id, description, pin);
      if (source.IsLinked()) {
         const GraphInputNode* input = FindLinkedGraphInput(node, source, pinName);
         if (input == nullptr) {
            return 0;
         }
         const auto index = std::ranges::find(m_Inputs, input->Input, &AnimationGraphInput::name);
         // Validation has checked that the graph input exists and is of the pin's type.
         assert(index != m_Inputs.end());
         return static_cast<uint32_t>(index - m_Inputs.begin());
      }
      // Every value input of the animation nodes is bound to a Float or Bool field.
      assert(source.IsInline());
      const void* properties = description.GetProperties(node.properties);
      if (source.field->type == FieldType::Bool) {
         m_Constants.push_back(source.field->Get<bool>(properties) ? 1.0f : 0.0f);
      } else {
         m_Constants.push_back(source.field->Get<float>(properties));
      }
      return static_cast<uint32_t>(m_Inputs.size() + m_Constants.size() - 1);
   }

   void WarnAboutUnusedNodes(const NodeId output) {
      for (const Node& node : m_Graph.GetNodes()) {
         if (node.id != output && !m_Reached.contains(node.id)) {
            Report(DiagnosticSeverity::Warning, node.id, {}, "Not connected to the output pose, so it does nothing");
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
   uint32_t m_StateCount = 0;
   // The nodes that lead to the output, to warn about the rest.
   std::unordered_set<NodeId> m_Reached;
   // The nodes compiled as poses, to report a pose used twice.
   std::unordered_set<NodeId> m_CompiledPoses;
};

}


std::optional<CompiledAnimationGraph> CompileAnimationGraph(const Graph& graph, const NodeRegistry& registry, std::vector<Diagnostic>& diagnostics) {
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
