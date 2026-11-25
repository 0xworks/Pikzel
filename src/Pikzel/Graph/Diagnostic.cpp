#include "Pikzel/Graph/Diagnostic.h"
#include "Pikzel/Graph/NodeRegistry.h"

#include <algorithm>
#include <cstddef>
#include <format>

namespace Pikzel {

std::string
FormatDiagnostic(const Diagnostic& diagnostic, const Graph& root, const NodeRegistry& registry) {
   std::string text = diagnostic.severity == DiagnosticSeverity::Error ? "Error" : "Warning";
   // Each id of the path is a node of the graph reached so far: the root, then the child graph,
   // of the node before, that holds the next.
   const Graph* graph = &root;
   for (std::size_t i = 0; i < diagnostic.path.size(); ++i) {
      const Node* node = graph != nullptr ? graph->FindNode(diagnostic.path[i]) : nullptr;
      text += i == 0 ? " at " : " > ";
      text += node != nullptr ? std::format("'{}'", GetNodeTitle(registry, *node)) : std::string("a missing node");
      graph = nullptr;
      if (node != nullptr && i + 1 < diagnostic.path.size()) {
         const auto child = std::ranges::find_if(node->children, [&](const ChildGraph& candidate) {
            return candidate.graph.FindNode(diagnostic.path[i + 1]) != nullptr;
         });
         graph = child != node->children.end() ? &child->graph : nullptr;
      }
   }
   if (!diagnostic.pin.empty()) {
      text += std::format("{} pin '{}'", diagnostic.path.empty() ? " at" : ",", diagnostic.pin);
   }
   return text + ": " + diagnostic.message;
}


bool
HasErrors(const std::vector<Diagnostic>& diagnostics) {
   return std::ranges::any_of(diagnostics, [](const Diagnostic& diagnostic) {
      return diagnostic.severity == DiagnosticSeverity::Error;
   });
}

}
