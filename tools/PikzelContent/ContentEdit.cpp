#include "PikzelContent/ContentEdit.h"

#include <algorithm>
#include <cstddef>
#include <format>
#include <stdexcept>
#include <utility>

namespace Pikzel {

namespace {

std::string_view
TrimSpaces(std::string_view text) {
   const std::size_t start = text.find_first_not_of(" \t\r");
   if (start == std::string_view::npos) {
      return {};
   }
   return text.substr(start, text.find_last_not_of(" \t\r") - start + 1);
}


// The first word of text, which may be in double quotes, removed from it with the spaces after it.
std::string
TakeWord(std::string_view& text) {
   std::size_t length = 0;
   std::string word;
   if (text.starts_with('"')) {
      const std::size_t end = text.find('"', 1);
      if (end == std::string_view::npos) {
         throw std::runtime_error("a quote is not closed");
      }
      word = text.substr(1, end - 1);
      length = end + 1;
   } else {
      length = std::min(text.find_first_of(" \t"), text.size());
      word = text.substr(0, length);
   }
   text = TrimSpaces(text.substr(length));
   return word;
}

}


std::vector<ScriptedEdit>
ParseEditScript(const std::string_view text) {
   std::vector<ScriptedEdit> edits;
   int lineNumber = 0;
   for (std::size_t start = 0; start < text.size();) {
      const std::size_t end = std::min(text.find('\n', start), text.size());
      std::string_view line = TrimSpaces(text.substr(start, end - start));
      start = end + 1;
      ++lineNumber;
      if (line.empty() || line.starts_with('#')) {
         continue;
      }
      try {
         const std::string verb = TakeWord(line);
         ContentEdit edit;
         if (verb == "set") {
            edit.kind = ContentEdit::Kind::Set;
         } else if (verb == "add") {
            edit.kind = ContentEdit::Kind::Add;
         } else if (verb == "remove") {
            edit.kind = ContentEdit::Kind::Remove;
         } else {
            throw std::runtime_error(std::format("'{}' is not set, add or remove", verb));
         }
         edit.target = ParseTarget(TakeWord(line));
         if (edit.kind == ContentEdit::Kind::Set) {
            edit.value = line;
         } else if (!line.empty() && edit.kind == ContentEdit::Kind::Add) {
            edit.value = TakeWord(line);
         }
         if (edit.kind != ContentEdit::Kind::Set && !line.empty()) {
            throw std::runtime_error(std::format("'{}' is left over. A name with spaces in it goes in double quotes", line));
         }
         edits.push_back({.line = lineNumber, .edit = std::move(edit)});
      } catch (const std::exception& e) {
         throw std::runtime_error(std::format("line {}: {}", lineNumber, e.what()));
      }
   }
   return edits;
}

}
