#include "Pikzel/Core/FieldSerialization.h"
#include "Pikzel/Core/Reflection.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pk = Pikzel;

namespace {

constexpr float s_Infinity = std::numeric_limits<float>::infinity();
constexpr float s_NaN = std::numeric_limits<float>::quiet_NaN();
constexpr float s_Max = std::numeric_limits<float>::max();

struct Sample {
   float Position = 0.0f;
   rtm::vector4f Offset = rtm::vector_zero();
};

// A field of every type that holds floats.
struct Numbers {
   float Number = 0.0f;
   std::array<float, 3> Triple = {};
   std::optional<float> Optional;
   rtm::vector4f Vector = rtm::vector_zero();
   rtm::quatf Rotation = rtm::quat_identity();
   std::map<std::string, float> NumberMap;
   std::map<std::string, rtm::vector4f> VectorMap;
   std::map<std::string, rtm::quatf> RotationMap;
   std::vector<Sample> Samples;
};


std::vector<pk::FieldDescription>
MakeNumbersFields() {
   return {
      pk::MakeField<&Numbers::Number>("number"),
      pk::MakeField<&Numbers::Triple>("triple"),
      pk::MakeField<&Numbers::Optional>("optional"),
      pk::MakeVector3Field<&Numbers::Vector>("vector"),
      pk::MakeQuaternionField<&Numbers::Rotation>("rotation"),
      pk::MakeField<&Numbers::NumberMap>("numberMap"),
      pk::MakeVector3MapField<&Numbers::VectorMap>("vectorMap"),
      pk::MakeQuaternionMapField<&Numbers::RotationMap>("rotationMap"),
      pk::MakeListField<&Numbers::Samples>("samples", {pk::MakeField<&Sample::Position>("position"), pk::MakeVector3Field<&Sample::Offset>("offset")}),
   };
}


Numbers
MakeNumbers(const float number, const rtm::quatf& rotation) {
   const rtm::vector4f vector = rtm::vector_set(1.0f, number, -2.0f);
   return {
      .Number = number,
      .Triple = {1.0f, number, -2.0f},
      .Optional = number,
      .Vector = vector,
      .Rotation = rotation,
      .NumberMap = {{"a", number}, {"b", 3.0f}},
      .VectorMap = {{"a", vector}},
      .RotationMap = {{"a", rotation}},
      .Samples = {{.Position = number, .Offset = vector}},
   };
}


// Writes every field as text, as a file holds it, and reads it back. isReplaced is whether every
// field said it had a number replaced.
Numbers
RoundTrip(const Numbers& numbers, bool& isEveryReplaced, bool& isAnyReplaced) {
   Numbers read;
   isEveryReplaced = true;
   isAnyReplaced = false;
   for (const pk::FieldDescription& field : MakeNumbersFields()) {
      CAPTURE(field.name);
      bool isReplaced = false;
      const std::string text = pk::WriteField(field, &numbers, {}, &isReplaced).dump();
      CAPTURE(text);
      CHECK_NOTHROW(pk::ReadField(field, pk::Json::parse(text), &read, field.name, {}));
      isEveryReplaced = isEveryReplaced && isReplaced;
      isAnyReplaced = isAnyReplaced || isReplaced;
   }
   return read;
}


void
CheckVector(const rtm::vector4f& vector, const float number) {
   CHECK(static_cast<float>(rtm::vector_get_x(vector)) == 1.0f);
   CHECK(static_cast<float>(rtm::vector_get_y(vector)) == number);
   CHECK(static_cast<float>(rtm::vector_get_z(vector)) == -2.0f);
}


void
CheckRotation(const rtm::quatf& rotation, const rtm::quatf& expected) {
   CHECK(rtm::quat_near_equal(rotation, expected, 0.0f));
}


void
CheckNumbers(const Numbers& numbers, const float number, const rtm::quatf& rotation) {
   CHECK(numbers.Number == number);
   CHECK(numbers.Triple == std::array{1.0f, number, -2.0f});
   CHECK(numbers.Optional == number);
   CheckVector(numbers.Vector, number);
   CheckRotation(numbers.Rotation, rotation);
   CHECK(numbers.NumberMap == std::map<std::string, float>{{"a", number}, {"b", 3.0f}});
   REQUIRE(numbers.VectorMap.contains("a"));
   CheckVector(numbers.VectorMap.at("a"), number);
   REQUIRE(numbers.RotationMap.contains("a"));
   CheckRotation(numbers.RotationMap.at("a"), rotation);
   REQUIRE(numbers.Samples.size() == 1);
   CHECK(numbers.Samples[0].Position == number);
   CheckVector(numbers.Samples[0].Offset, number);
}

}


TEST_CASE("Numbers JSON cannot hold are written as ones that read back", "[Serialization]") {
   bool isEveryReplaced = false;
   bool isAnyReplaced = false;

   SECTION("Infinities, as the largest number") {
      const float sign = GENERATE(1.0f, -1.0f);
      const Numbers read = RoundTrip(MakeNumbers(sign * s_Infinity, rtm::quat_set(0.0f, sign * s_Infinity, 0.0f, 1.0f)), isEveryReplaced, isAnyReplaced);
      CheckNumbers(read, sign * s_Max, rtm::quat_identity());
      CHECK(isEveryReplaced);
   }

   SECTION("Not a number, as zero") {
      const Numbers read = RoundTrip(MakeNumbers(s_NaN, rtm::quat_set(0.0f, s_NaN, 0.0f, 1.0f)), isEveryReplaced, isAnyReplaced);
      CheckNumbers(read, 0.0f, rtm::quat_identity());
      CHECK(isEveryReplaced);
   }

   SECTION("Every finite number, the largest and smallest among them, as itself") {
      const float number = GENERATE(0.1f, s_Max, -s_Max, std::numeric_limits<float>::min(), std::numeric_limits<float>::denorm_min());
      const rtm::quatf rotation = rtm::quat_set(0.0f, 0.6f, 0.0f, 0.8f);
      const Numbers read = RoundTrip(MakeNumbers(number, rotation), isEveryReplaced, isAnyReplaced);
      CheckNumbers(read, number, rotation);
      CHECK_FALSE(isAnyReplaced);
   }
}


TEST_CASE("A quaternion that is no rotation is written as no rotation", "[Serialization]") {
   const pk::FieldDescription field = pk::MakeQuaternionField<&Numbers::Rotation>("rotation");
   // Zero, and one whose length is too large for a float.
   const float component = GENERATE(0.0f, s_Max);
   const Numbers numbers{.Rotation = rtm::quat_set(component, component, component, component)};
   bool isReplaced = false;
   Numbers read{.Rotation = rtm::quat_set(1.0f, 0.0f, 0.0f, 0.0f)};
   REQUIRE_NOTHROW(pk::ReadField(field, pk::WriteField(field, &numbers, {}, &isReplaced), &read, "rotation", {}));
   CheckRotation(read.Rotation, rtm::quat_identity());
   CHECK(isReplaced);
}


TEST_CASE("Numbers too large for a float in a JSON object are written as ones that read back", "[Serialization]") {
   struct Holder {
      std::string Object;
   };
   const pk::FieldDescription field = pk::MakeJsonObjectField<&Holder::Object>("object");
   bool isReplaced = false;

   const Holder large{.Object = R"({"z": 1e300, "a": {"list": [1, -1e39, "text", 0.5]}, "id": 18446744073709551615})"};
   Holder read;
   REQUIRE_NOTHROW(pk::ReadField(field, pk::WriteField(field, &large, {}, &isReplaced), &read, "object", {}));
   CHECK(isReplaced);
   // Everything else is as it was, the order of the keys included.
   CHECK(pk::Json::parse(read.Object) == pk::Json{{"z", s_Max}, {"a", {{"list", {1, -s_Max, "text", 0.5f}}}}, {"id", std::numeric_limits<uint64_t>::max()}});
   CHECK(read.Object.starts_with(R"({"z")"));

   isReplaced = false;
   const Holder ordinary{.Object = R"({"a":1.5})"};
   CHECK(pk::WriteField(field, &ordinary, {}, &isReplaced).dump() == ordinary.Object);
   CHECK_FALSE(isReplaced);

   const Holder broken{.Object = R"({"a": 1e300)"};
   CHECK_THROWS(pk::WriteField(field, &broken, {}));
}
