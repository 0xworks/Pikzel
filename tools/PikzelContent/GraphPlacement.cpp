#include "PikzelContent/GraphPlacement.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Graph/Graph.h"
#include "Pikzel/Graph/NodeRegistry.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <optional>
#include <ranges>
#include <vector>

namespace Pikzel {

namespace {

// In logical pixels, as positions are. The editor sizes a node by its text when it draws it, so
// these are only near the mark, and err on the large side.
constexpr float s_ColumnWidth = 340.0f;
constexpr float s_HeaderHeight = 50.0f;
constexpr float s_RowHeight = 28.0f;
constexpr float s_Gap = 30.0f;


// About how tall the editor draws the node: its title, then a row for each input and field, with its
// outputs beside them.
float
EstimateHeight(const NodeRegistry& nodes, const ChildGraphSlot* slot, const Node& node) {
   const NodeDescription* const description = nodes.FindNode(node.type);
   if (description == nullptr || node.unknownData) {
      return s_HeaderHeight;
   }
   std::size_t outputs = 0;
   std::size_t rows = description->fields.size();
   for (const PinDescription& pin : GetNodePins(*description, slot)) {
      outputs += pin.direction == PinDirection::Output ? 1 : 0;
      // Those that have a field were counted with the fields.
      rows += pin.direction == PinDirection::Input && !pin.field && !pin.listField ? 1 : 0;
   }
   const void* const properties = description->GetProperties(node.properties);
   for (const FieldDescription& field : description->fields) {
      if (field.type == FieldType::List && properties != nullptr) {
         rows += field.GetListSize(properties) * (field.elementFields.size() + 1);
      }
   }
   return s_HeaderHeight + s_RowHeight * static_cast<float>(std::max(rows, outputs));
}


// Places the nodes of one graph.
class Placer {
public:
   Placer(Graph& graph, const NodeRegistry& nodes, const ChildGraphSlot* slot)
   : m_Graph(graph)
   , m_Nodes(nodes)
   , m_Slot(slot) {}

   void Run() {
      const GraphKindDescription* const kind = m_Nodes.FindGraphKind(m_Graph.GetKind());
      m_IsForwards = kind != nullptr && kind->allowsCycles;
      while (const std::optional<NodeId> node = FindNext()) {
         Place(*node);
      }
   }

private:
   const std::array<float, 2>* FindPosition(const NodeId node) const {
      const auto& positions = m_Graph.GetLayout().positions;
      const auto found = positions.find(node);
      return found != positions.end() ? &found->second : nullptr;
   }

   bool HasLinkInto(const NodeId node) const {
      return std::ranges::any_of(m_Graph.GetLinks(), [&](const Link& link) {
         return link.to.node == node;
      });
   }

   // Whether node feeds a node that has still to be placed.
   bool FeedsUnplaced(const NodeId node) const {
      return std::ranges::any_of(m_Graph.GetLinks(), [&](const Link& link) {
         return link.from.node == node && FindPosition(link.to.node) == nullptr;
      });
   }

   std::optional<NodeId> FindNext() const {
      // In the order they were added, so that they go down a column in it.
      std::vector<NodeId> unplaced;
      for (const Node& node : m_Graph.GetNodes()) {
         if (FindPosition(node.id) == nullptr) {
            unplaced.push_back(node.id);
         }
      }
      if (unplaced.empty()) {
         return std::nullopt;
      }
      auto next = unplaced.end();
      if (m_IsForwards) {
         // One led to by a node already placed if there is such a node, and otherwise one that starts a
         // chain.
         next = std::ranges::find_if(unplaced, [&](const NodeId node) {
            return FindNeighbour(node, false).has_value();
         });
         if (next == unplaced.end()) {
            next = std::ranges::find_if(unplaced, [&](const NodeId node) {
               return !HasLinkInto(node);
            });
         }
      } else {
         // After all that it feeds, so that it can go to the left of all of it.
         next = std::ranges::find_if(unplaced, [&](const NodeId node) {
            return !FeedsUnplaced(node);
         });
      }
      // There may be none if the links make a cycle.
      return next != unplaced.end() ? *next : unplaced.front();
   }

   // The position of the placed node that node feeds (or is fed by), nearest to where it will go: the
   // leftmost of those it feeds, or the rightmost of those that feed it.
   std::optional<std::array<float, 2>> FindNeighbour(const NodeId node, const bool isFedByNode) const {
      std::optional<std::array<float, 2>> nearest;
      for (const Link& link : m_Graph.GetLinks()) {
         if ((isFedByNode ? link.from.node : link.to.node) != node) {
            continue;
         }
         const std::array<float, 2>* const position = FindPosition(isFedByNode ? link.to.node : link.from.node);
         if (position != nullptr && (!nearest || (isFedByNode ? (*position)[0] < (*nearest)[0] : (*position)[0] > (*nearest)[0]))) {
            nearest = *position;
         }
      }
      return nearest;
   }

   void Place(const NodeId node) {
      std::array<float, 2> position = {0.0f, 0.0f};
      // A state is placed by what leads to it, and any other node by what it feeds, if it can be.
      const bool isFedByNodeFirst = !m_IsForwards;
      if (const auto first = FindNeighbour(node, isFedByNodeFirst)) {
         position = {(*first)[0] + (isFedByNodeFirst ? -s_ColumnWidth : s_ColumnWidth), (*first)[1]};
      } else if (const auto second = FindNeighbour(node, !isFedByNodeFirst)) {
         position = {(*second)[0] + (isFedByNodeFirst ? s_ColumnWidth : -s_ColumnWidth), (*second)[1]};
      } else if (!m_Graph.GetLayout().positions.empty()) {
         // Linked to nothing, so below everything.
         const auto positions = m_Graph.GetLayout().positions | std::views::values;
         position = {std::ranges::min(positions, {}, [](const auto& p) {
                        return p[0];
                     })[0],
                     std::ranges::max(positions, {}, [](const auto& p) {
                        return p[1];
                     })[1]};
      }
      MoveClear(node, position);
      m_Graph.GetLayout().positions[node] = position;
   }

   // Moves position down until node, there, would not overlap a node already placed.
   void MoveClear(const NodeId node, std::array<float, 2>& position) const {
      const float height = EstimateHeight(m_Nodes, m_Slot, *m_Graph.FindNode(node));
      bool isClear = false;
      while (!isClear) {
         isClear = true;
         for (const Node& other : m_Graph.GetNodes()) {
            const std::array<float, 2>* const placed = FindPosition(other.id);
            if (placed == nullptr || std::abs((*placed)[0] - position[0]) >= s_ColumnWidth) {
               continue;
            }
            const float bottom = (*placed)[1] + EstimateHeight(m_Nodes, m_Slot, other) + s_Gap;
            if (position[1] < bottom && position[1] + height + s_Gap > (*placed)[1]) {
               position[1] = bottom;
               isClear = false;
            }
         }
      }
   }

   Graph& m_Graph;
   const NodeRegistry& m_Nodes;
   const ChildGraphSlot* m_Slot = nullptr;
   // Whether nodes go to the right of what leads to them, as states do.
   bool m_IsForwards = false;
};

}


void
PlaceNewNodes(Graph& graph, const NodeRegistry& nodes, const ChildGraphSlot* slot) {
   Placer(graph, nodes, slot).Run();
   for (const Node& constNode : graph.GetNodes()) {
      Node& node = *graph.FindNode(constNode.id);
      const NodeDescription* const description = nodes.FindNode(node.type);
      for (ChildGraph& child : node.children) {
         PlaceNewNodes(child.graph, nodes, description != nullptr ? description->FindChildGraph(child.slot) : nullptr);
      }
   }
}

}
