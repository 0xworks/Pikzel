#include "Pikzel/Core/JsonText.h"

#include <cstddef>

namespace Pikzel {

std::string
PutNumberArraysOnOneLine(const std::string_view json) {
   // Works on the text, as nlohmann's own writer cannot be told to lay some arrays out differently.
   std::string result;
   result.reserve(json.size());
   bool isInString = false;
   for (std::size_t i = 0; i < json.size(); ++i) {
      const char c = json[i];
      result += c;
      if (isInString) {
         if (c == '\\') {
            // Whatever is escaped, a quote above all, does not end the string.
            result += json[++i];
         } else if (c == '"') {
            isInString = false;
         }
      } else if (c == '"') {
         isInString = true;
      } else if (c == '[') {
         // Outside strings, only numbers are made of these. Anything else in the array, such as
         // another array, stops the search before its end.
         const std::size_t end = json.find_first_not_of("0123456789+-.eE, \r\n\t", i + 1);
         if (end == std::string_view::npos || json[end] != ']') {
            continue;
         }
         for (const char element : json.substr(i + 1, end - i - 1)) {
            if (element == ',') {
               result += ", ";
            } else if (element != ' ' && element != '\r' && element != '\n' && element != '\t') {
               result += element;
            }
         }
         result += ']';
         i = end;
      }
   }
   return result;
}

}
