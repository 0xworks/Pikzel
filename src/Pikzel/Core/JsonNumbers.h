#pragma once

#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Numbers that JSON cannot hold, in the files the engine and its tools save.
//
// JSON has no way of writing infinities or NaN, and nlohmann would write null, which does not read
// back as a number. This is the one rule for what every file holds instead (see "Only finite
// numbers" in docs/SceneSerialization.md). Files made of described fields apply it as each field is
// written (WriteFloat in FieldSerialization.h); files with writers of their own apply it to the
// finished document, with ReplaceNonFinite.
namespace Pikzel {

// value if it is finite, and otherwise the nearest number that is: the largest float of its sign for
// an infinity, 0 for NaN. If isReplaced is given, it is set if the value was replaced (and otherwise
// left as it is).
float ToFinite(float value, bool* isReplaced = nullptr);

// Replaces, as ToFinite does, every number in json that is not finite as a float, which includes a
// double too large for one. Returns where each was, such as "bones/2/radius". A template, as files
// differ in which nlohmann::basic_json they are written with.
template<typename JsonType>
std::vector<std::string>
ReplaceNonFinite(JsonType& json, const std::string& path = {}) {
   std::vector<std::string> replaced;
   if (json.is_structured()) {
      for (auto& [key, value] : json.items()) {
         replaced.append_range(ReplaceNonFinite(value, path.empty() ? key : std::format("{}/{}", path, key)));
      }
   } else if (json.is_number_float()) {
      bool isReplaced = false;
      const float number = ToFinite(json.template get<float>(), &isReplaced);
      if (isReplaced) {
         json = number;
         replaced.push_back(path);
      }
   }
   return replaced;
}

// Logs a warning for each number ReplaceNonFinite replaced. file says what kind of file it is in.
void WarnReplacedNumbers(std::string_view file, std::span<const std::string> replaced);

}
