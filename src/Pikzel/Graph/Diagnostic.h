#pragma once

#include "Pikzel/Graph/Graph.h"

#include <string>
#include <vector>

// A problem found in a graph, by validation (GraphValidation.h) or by a domain's compiler.
//
// Diagnostics are data rather than log messages or exceptions, so that each tool can present
// them its own way: the graph editor marks the nodes they concern, and command-line tools print
// them (FormatDiagnostic). A graph can have many problems at once, and reporting them all lets
// an author fix them all in one pass.
namespace Pikzel {

enum class DiagnosticSeverity {
   // The graph can still be compiled, but something is probably not what the author meant.
   Warning,
   // The graph cannot be compiled.
   Error,
};

struct Diagnostic {
   DiagnosticSeverity severity = DiagnosticSeverity::Error;
   // The node concerned, as the ids of the nodes leading to it from the root graph: {4} is node 4
   // of the root graph, and {4, 2} is node 2 of a graph owned by node 4. Empty when the
   // diagnostic is about the root graph itself. One about a child graph as a whole names the
   // node that owns it.
   std::vector<NodeId> path;
   // The pin concerned, or empty.
   std::string pin;
   std::string message;
};

// "Error at node 4 > 2, pin 'a': ..." for showing outside the editor.
std::string FormatDiagnostic(const Diagnostic& diagnostic);

// Whether any of the diagnostics is an error.
bool HasErrors(const std::vector<Diagnostic>& diagnostics);

}
