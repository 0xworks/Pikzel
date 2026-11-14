#include "Pikzel/Input/InputCodes.h"

#include <catch2/catch_test_macros.hpp>

#include <cstddef>
#include <set>
#include <string_view>

namespace pk = Pikzel;

namespace {

// Every code's name parses back to the code, and no two codes share a name.
template<typename Code>
void CheckNamesRoundTrip(std::optional<Code> (*parse)(std::string_view)) {
   std::set<std::string_view> names;
   for (size_t i = 0; i < static_cast<size_t>(Code::Count); ++i) {
      const auto code = static_cast<Code>(i);
      const std::string_view name = pk::GetName(code);
      CHECK_FALSE(name.empty());
      CHECK(names.insert(name).second);
      CHECK(parse(name) == code);
   }
}

}


TEST_CASE("Input code names parse back to their codes", "[input]") {
   CheckNamesRoundTrip<pk::Key>(pk::ParseKey);
   CheckNamesRoundTrip<pk::MouseButton>(pk::ParseMouseButton);
   CheckNamesRoundTrip<pk::MouseAxis>(pk::ParseMouseAxis);
   CheckNamesRoundTrip<pk::GamepadButton>(pk::ParseGamepadButton);
   CheckNamesRoundTrip<pk::GamepadAxis>(pk::ParseGamepadAxis);
}


TEST_CASE("Unknown input code names parse to nothing", "[input]") {
   CHECK_FALSE(pk::ParseKey("w").has_value());
   CHECK_FALSE(pk::ParseKey("").has_value());
   CHECK_FALSE(pk::ParseGamepadButton("A").has_value());
   CHECK(pk::ParseKey("W") == pk::Key::W);
}
