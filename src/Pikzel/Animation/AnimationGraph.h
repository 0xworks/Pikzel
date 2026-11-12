#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Graph/Diagnostic.h"
#include "Pikzel/Graph/Graph.h"

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Compiled animation graphs: the runtime form of an authored animation graph (see
// AnimationNodes.h), and the compiler that makes it.
//
// An authored graph is made for editing: nodes held as type names and type-erased properties,
// links found by searching, values that may come from a link or from the node. The compiled
// graph is made for playing: a flat array of nodes, each a small struct of indices, with every
// question about where a value comes from answered once, by the compiler.
//
// Unlike the math graph (examples/NodeGraph/MathCompiler.h), an animation graph is not
// evaluated as a loop over every node. Only what reaches the output pose is compiled, and it is
// evaluated by following the tree of poses down from its root, so that parts of it that are not
// in use (the clips of states not active, the inputs of a blend at no weight) cost nothing, and a Play Clip that is not in use keeps its time rather than
// running on unseen.
//
// The compiled graph is never changed by playing it. Everything that changes (playback times,
// graph input values) belongs to an AnimationGraphInstance, one per character, so that a crowd of
// characters shares one compiled graph. It refers to clips by AssetId and to no skeleton:
// loading the clips, and checking they suit a character's skeleton, is the AnimationSystem's
// job, and the same graph plays on any skeleton its clips were made for.
namespace Pikzel {

class NodeRegistry;

// No node: the root of an empty graph, which leaves the skeleton in its rest pose.
inline constexpr uint32_t NoAnimationNode = std::numeric_limits<uint32_t>::max();

enum class AnimationNodeKind : uint8_t {
   PlayClip,
   SampleClip,
   Blend,
};

// One node of a compiled graph.
//
// Play Clip and Sample Clip are leaves, making a pose from a clip. Blend takes the poses of two
// other nodes as its inputs.
struct AnimationGraphNode {
   AnimationNodeKind kind = AnimationNodeKind::PlayClip;
   // A Play Clip's or Sample Clip's clip: an index into the graph's clips. Unused by Blend.
   uint32_t clip = 0;
   // The value slot (see CompiledAnimationGraph) of its one number: a Play Clip's speed, a
   // Sample Clip's normalized time, or a Blend's weight.
   uint32_t value = 0;
   // The value slot of a Blend's Synchronise flag, which is on while the slot is not zero. A
   // slot rather than a flag, so that gameplay can turn synchronisation on and off through a Bool
   // graph input. Unused by the leaves.
   uint32_t sync = 0;
   // A Blend's two input poses (a, then b), as indices of nodes, which always come before it.
   // Unused by the leaves.
   std::array<uint32_t, 2> inputs = {NoAnimationNode, NoAnimationNode};
   // A Play Clip's playback time, or a Blend's shared time (used while it is synchronised), is
   // kept in the instance, at this index. Unused by Sample Clip.
   uint32_t state = 0;
   // Whether a Play Clip loops. A Blend's shared time loops only if every Play Clip beneath it
   // does, so that a one-shot in a sync group stops at its end rather than going round.
   bool isLooping = true;
   // The authored node it was compiled from, so that tools can show what a node is doing in the
   // graph they edit.
   NodeId source = NodeId::Invalid;

   bool operator==(const AnimationGraphNode&) const = default;
};

// The types of value an animation graph input can have.
//
// Both are held as floats, in the one array of value slots (see CompiledAnimationGraph): a Bool
// as 1 (true) or 0 (false), and read as true when not zero. One array keeps slots, constants and
// the Animator's saved values (a map of name to float) simple, at the cost of the slots not
// carrying their type: the compiler, which links only Bool inputs to Bool pins, and the
// constructor's checks of graph inputs' types, are what keep a node reading the right kind of
// value. The type is kept so that tools can show a Bool as a checkbox rather than a number.
enum class AnimationValueType : uint8_t {
   Float,
   Bool,
};

// A value supplied by gameplay, by name, such as a character's speed.
struct AnimationGraphInput {
   std::string name;
   AnimationValueType type = AnimationValueType::Float;
   // For a Bool, 1 or 0.
   float defaultValue = 0.0f;
   // Hints for tools that set the input's value, copied from the source graph's input (see
   // GraphInput): limits (min == max means none) and a unit to show after the value. They are
   // kept in the compiled graph because tools such as the Animator's inspector only see that,
   // not the source. Nothing enforces the limits: gameplay may set any value. Unused by Bools.
   float min = 0.0f;
   float max = 0.0f;
   std::string unit;

   bool operator==(const AnimationGraphInput&) const = default;
};

// The compiled graph.
//
// The values nodes read are slots in one array of floats per instance, laid out as
//
//    [graph inputs | constants]
//
// Graph inputs are set on each instance. Constants are the values written on nodes for inputs
// that are not linked; they are copied into an instance once, when it is made, as they never
// change without the graph being compiled again.
//
// The nodes are in the order the compiler finished them, inputs before the nodes that take them,
// as a skeleton's joints come parents first. The constructor checks this, and that each node is
// the input of at most one other, which is what makes the nodes a tree: following inputs from
// the root can neither loop nor reach a node twice.
class CompiledAnimationGraph {
public:
   // A graph with no nodes, which leaves the skeleton in its rest pose.
   CompiledAnimationGraph() = default;

   // root is the node whose pose is the graph's result, or NoAnimationNode for a graph with no
   // nodes. Throws std::invalid_argument if root is not a node (or is NoAnimationNode when
   // there are nodes), a node is of no known kind, a leaf's clip is not one of clips, a node's
   // value (or a Blend's sync) is not a slot, or is a graph input of the wrong type, or a Blend's
   // input is not a node before it or is another node's input too.
   CompiledAnimationGraph(std::vector<AnimationGraphNode> nodes, uint32_t root, std::vector<AssetId> clips, std::vector<AnimationGraphInput> inputs, std::vector<float> constants);

   std::span<const AnimationGraphNode> GetNodes() const;
   uint32_t GetRoot() const;
   // Every clip the graph plays, each once.
   std::span<const AssetId> GetClips() const;
   std::span<const AnimationGraphInput> GetInputs() const;
   std::span<const float> GetConstants() const;

   // The index of the graph input with the name, which is also its value slot.
   std::optional<uint32_t> FindInput(std::string_view name) const;

   // How many value slots, and playback states, an instance needs.
   uint32_t GetValueCount() const;
   uint32_t GetStateCount() const;

   // How many poses an instance must hold, besides the one it evaluates into, to blend: one per
   // level of blends nested in their b inputs (see AnimationGraphInstance::EvaluatePose).
   uint32_t GetPoseBufferCount() const;

   bool operator==(const CompiledAnimationGraph&) const = default;

private:
   std::vector<AnimationGraphNode> m_Nodes;
   uint32_t m_Root = NoAnimationNode;
   std::vector<AssetId> m_Clips;
   std::vector<AnimationGraphInput> m_Inputs;
   std::vector<float> m_Constants;
   // Derived from the nodes.
   uint32_t m_StateCount = 0;
   uint32_t m_PoseBufferCount = 0;
};

// Compiles an animation graph (see AnimationNodes.h). Validates it first; returns nothing, with
// diagnostics saying why, if it has errors. Nodes that do not lead to the output pose are left
// out, with a warning, as they could not affect it.
std::optional<CompiledAnimationGraph> CompileAnimationGraph(const Graph& graph, const NodeRegistry& registry, std::vector<Diagnostic>& diagnostics);

}
