#include "Pikzel/Core/JsonText.h"

#include <catch2/catch_test_macros.hpp>

#include <nlohmann/json.hpp>

#include <string>

namespace pk = Pikzel;


TEST_CASE("JSON files have arrays of numbers on one line, and everything else indented", "[core][json]") {
   const nlohmann::ordered_json json = {
      {"position", {0.5, -1.0, 1e-20}},
      {"names", {"a", "b"}},
      {"mixed", {1, "b"}},
      {"nested", {{1, 2}, {3, 4}}},
      {"empty", nlohmann::ordered_json::array()},
   };
   CHECK(pk::WriteJsonText(json) == R"({
   "position": [0.5, -1.0, 1e-20],
   "names": [
      "a",
      "b"
   ],
   "mixed": [
      1,
      "b"
   ],
   "nested": [
      [1, 2],
      [3, 4]
   ],
   "empty": []
}
)");
}


TEST_CASE("Strings that look like arrays of numbers are left alone", "[core][json]") {
   const nlohmann::ordered_json json = {
      {"[1,  2]", "[1,  2]"},
      {"quoted", "\"[1,  2]"},
      {"backslash", "\\"},
      {"after", {1, 2}},
   };
   const std::string text = pk::WriteJsonText(json);
   CHECK(nlohmann::ordered_json::parse(text) == json);
   CHECK(text.contains("\"after\": [1, 2]"));
   CHECK(pk::PutNumberArraysOnOneLine(text) == text);
}
