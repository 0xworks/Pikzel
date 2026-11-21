#include "Pikzel/Graph/Diagnostic.h"

#include <algorithm>
#include <cstddef>
#include <format>

namespace Pikzel {

std::string
FormatDiagnostic(const Diagnostic& diagnostic) {
   std::string text = diagnostic.severity == DiagnosticSeverity::Error ? "Error" : "Warning";
   if (!diagnostic.path.empty()) {
      text += " at node ";
      for (std::size_t i = 0; i < diagnostic.path.size(); ++i) {
         text += std::format("{}{}", i == 0 ? "" : " > ", diagnostic.path[i]);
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
