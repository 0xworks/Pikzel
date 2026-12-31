#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Physics/RagdollDefinition.h"
#include "PikzelAssetPipeline/RagdollFile.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace pk = Pikzel;

namespace {

// A small humanoid's worth of bones: a capsule pelvis, a box chest on a ball joint, a sphere head,
// and a leg of a ball-jointed thigh, its cone aimed forwards, and a hinged shin that relaxes bent.
pk::RagdollSource
MakeRagdoll() {
   pk::RagdollSource source{.skeleton = {.High = 1, .Low = 2}};
   pk::RagdollDefinition& ragdoll = source.ragdoll;
   ragdoll.jointFriction = 4.5f;
   ragdoll.relaxedHertz = 0.5f;
   ragdoll.relaxedDampingRatio = 0.9f;
   ragdoll.limitFriction = 20.0f;
   ragdoll.softLimitAngle = 0.25f;
   ragdoll.muscleHertz = 12.0f;
   ragdoll.muscleDampingRatio = 0.8f;
   ragdoll.bones.push_back({.joint = "Hips", .shape = {.center = {0.0f, 0.05f, 0.0f}, .axis = {1.0f, 0.0f, 0.0f}, .radius = 0.12f, .halfLength = 0.08f, .density = 1050.0f}});
   ragdoll.bones.push_back({
      .joint = "Spine2",
      .parent = "Hips",
      .shape = {.type = pk::RagdollShapeType::Box, .center = {0.0f, 0.15f, 0.0f}, .halfExtents = {0.18f, 0.15f, 0.1f}, .rotation = {0.0f, 0.0f, 0.6f, 0.8f}},
      .constraint = {.type = pk::RagdollJointType::Ball, .axis = {0.0f, 1.0f, 0.0f}, .coneAngle = 0.4f, .lowerTwistAngle = -0.25f, .upperTwistAngle = 0.5f},
   });
   ragdoll.bones.push_back({
      .joint = "Head",
      .parent = "Spine2",
      .shape = {.type = pk::RagdollShapeType::Sphere, .center = {0.0f, 0.1f, 0.02f}, .radius = 0.11f},
      .constraint = {.type = pk::RagdollJointType::Ball, .coneAngle = pk::MaxRagdollConeAngle, .lowerTwistAngle = -pk::MaxRagdollJointAngle, .upperTwistAngle = pk::MaxRagdollJointAngle},
      // A loose neck.
      .muscleStrength = 0.25f,
   });
   ragdoll.bones.push_back({
      .joint = "LeftUpLeg",
      .parent = "Hips",
      .shape = {.center = {0.0f, 0.22f, 0.0f}, .radius = 0.08f, .halfLength = 0.15f},
      .constraint = {.type = pk::RagdollJointType::Ball, .axis = {0.0f, -1.0f, 0.0f}, .coneAngle = 0.8f, .coneAxis = std::array{0.0f, -0.8f, 0.6f}, .lowerTwistAngle = -0.3f, .upperTwistAngle = 0.3f},
   });
   ragdoll.bones.push_back({
      .joint = "LeftLeg",
      .parent = "LeftUpLeg",
      .shape = {.center = {0.0f, 0.2f, 0.0f}, .radius = 0.06f, .halfLength = 0.16f},
      .constraint = {.type = pk::RagdollJointType::Hinge, .axis = {1.0f, 0.0f, 0.0f}, .lowerAngle = 0.0f, .upperAngle = 2.4f},
      // 50 degrees about the axle.
      .relaxedRotation = {0.42261827f, 0.0f, 0.0f, 0.90630776f},
      .isSelfColliding = true,
   });
   return source;
}


// Writes source with one change made by edit, and parses it back, so that each test of a bad
// ragdoll differs from a good one in only the way it tests.
template<typename Edit>
void
CheckRejected(Edit edit) {
   pk::RagdollSource source = MakeRagdoll();
   edit(source.ragdoll);
   CHECK_THROWS_AS(pk::CheckRagdollDefinition(source.ragdoll), std::invalid_argument);
   CHECK_THROWS_AS(pk::ParseRagdollSource(pk::WriteRagdollSource(source)), std::runtime_error);
}


constexpr pk::AssetId s_Id{.High = 0x1234, .Low = 0x5678};
constexpr float s_NaN = std::numeric_limits<float>::quiet_NaN();

}


TEST_CASE("Ragdoll files round-trip, keeping their bones' order and only each shape's own fields", "[asset][ragdoll]") {
   const pk::RagdollSource source = MakeRagdoll();
   CHECK_NOTHROW(pk::CheckRagdollDefinition(source.ragdoll));
   const std::string text = pk::WriteRagdollSource(source);
   CHECK(text.find(R"("format": "Pikzel Ragdoll")") != std::string::npos);
   CHECK(text.find(R"("jointFriction": 4.5)") != std::string::npos);
   // Shortest decimal forms, not the doubles the floats widen to.
   CHECK(text.find(R"("radius": 0.12)") != std::string::npos);
   // Parents first, as declared, not sorted.
   CHECK(text.find("\"Spine2\"") < text.find("\"LeftUpLeg\""));
   // A sphere writes no axis or extents, and the root no constraint.
   CHECK(text.find(R"("kind": "hinge")") != std::string::npos);
   CHECK(text.find(R"("lowerTwist")") != std::string::npos);
   CHECK(text.find(R"("relaxedHertz": 0.5)") != std::string::npos);
   CHECK(text.find(R"("softLimitAngle": 0.25)") != std::string::npos);
   CHECK(text.find(R"("muscleHertz": 12.0)") != std::string::npos);
   // Only the head is driven at other than full strength.
   CHECK(text.find(R"("muscleStrength": 0.25)") != std::string::npos);
   CHECK(text.find(R"("muscleStrength")") == text.rfind(R"("muscleStrength")"));
   // Only the shin collides with the other bones.
   CHECK(text.find(R"("selfColliding": true)") != std::string::npos);
   CHECK(text.find(R"("selfColliding")") == text.rfind(R"("selfColliding")"));
   // Only the thigh's cone is moved, and only the shin relaxes away from its bind pose.
   CHECK(text.find(R"("coneAxis")") == text.rfind(R"("coneAxis")"));
   CHECK(text.find(R"("relaxedRotation")") == text.rfind(R"("relaxedRotation")"));
   CHECK(text.find(R"("relaxedRotation")") > text.find("\"LeftLeg\""));

   // Fields a shape does not write come back as their defaults, so compare with those reset.
   pk::RagdollSource expected = source;
   for (pk::RagdollBone& bone : expected.ragdoll.bones) {
      const pk::RagdollShape defaults;
      if (bone.shape.type != pk::RagdollShapeType::Capsule) {
         bone.shape.axis = defaults.axis;
         bone.shape.halfLength = defaults.halfLength;
      }
      if (bone.shape.type == pk::RagdollShapeType::Box) {
         bone.shape.radius = defaults.radius;
      } else {
         bone.shape.halfExtents = defaults.halfExtents;
         bone.shape.rotation = defaults.rotation;
      }
      const pk::RagdollJoint jointDefaults;
      if (bone.parent.empty()) {
         bone.constraint = jointDefaults;
      } else if (bone.constraint.type == pk::RagdollJointType::Ball) {
         bone.constraint.lowerAngle = jointDefaults.lowerAngle;
         bone.constraint.upperAngle = jointDefaults.upperAngle;
      } else {
         bone.constraint.coneAngle = jointDefaults.coneAngle;
         bone.constraint.lowerTwistAngle = jointDefaults.lowerTwistAngle;
         bone.constraint.upperTwistAngle = jointDefaults.upperTwistAngle;
      }
   }
   CHECK(pk::ParseRagdollSource(text) == expected);
   CHECK(pk::ParseRagdollSource(pk::WriteRagdollSource(expected)) == expected);

   // A ragdoll with no skeleton chosen and no bones yet, as the editor first makes one.
   CHECK(pk::ParseRagdollSource(pk::WriteRagdollSource({})) == pk::RagdollSource{});
}


TEST_CASE("Ragdoll files written by hand take defaults and have their axes normalised", "[asset][ragdoll]") {
   const pk::RagdollSource source = pk::ParseRagdollSource(R"({
      "format": "Pikzel Ragdoll", "version": 2,
      "bones": [
         {"name": "Hips", "radius": 0.2},
         {"name": "Spine", "parent": "Hips", "shape": "capsule", "axis": [0, 3, 4],
          "constraint": {"kind": "hinge", "axis": [2, 0, 0], "lowerAngle": -1, "upperAngle": 1}}
      ]
   })");
   CHECK(source.skeleton.IsNull());
   CHECK(source.ragdoll.jointFriction == pk::RagdollDefinition{}.jointFriction);
   REQUIRE(source.ragdoll.bones.size() == 2);
   const pk::RagdollBone& hips = source.ragdoll.bones[0];
   CHECK(hips.shape.type == pk::RagdollShapeType::Capsule);
   CHECK(hips.shape.radius == 0.2f);
   CHECK(hips.shape.density == pk::RagdollShape{}.density);
   const pk::RagdollBone& spine = source.ragdoll.bones[1];
   CHECK(spine.shape.axis == std::array{0.0f, 0.6f, 0.8f});
   CHECK(spine.constraint.type == pk::RagdollJointType::Hinge);
   CHECK(spine.constraint.axis == std::array{1.0f, 0.0f, 0.0f});
   CHECK(spine.constraint.lowerAngle == -1.0f);

   // Fields added after the first files were written take defaults that leave those files meaning
   // what they did: no relaxed spring, no soft limits, cones on the bones' axes, bind pose relaxed.
   CHECK(source.ragdoll.relaxedHertz == 0.0f);
   CHECK(source.ragdoll.softLimitAngle == 0.0f);
   CHECK(!spine.constraint.coneAxis);
   CHECK(spine.relaxedRotation == std::array{0.0f, 0.0f, 0.0f, 1.0f});
}


TEST_CASE("A version 1 ragdoll file keeps its muscles' settings, which had other names", "[asset][ragdoll]") {
   const std::string bones = R"([
      {"name": "Hips", "shape": "sphere", "radius": 0.1},
      {"name": "Spine", "parent": "Hips", "shape": "sphere", "radius": 0.1, "constraint": {"kind": "ball"}, "poweredStrength": 0.25}
   ])";
   const pk::RagdollSource source = pk::ParseRagdollSource(R"({"format": "Pikzel Ragdoll", "version": 1, "poweredHertz": 12.0, "poweredDampingRatio": 0.8, "bones": )" + bones + "}");
   CHECK(source.ragdoll.muscleHertz == 12.0f);
   CHECK(source.ragdoll.muscleDampingRatio == 0.8f);
   REQUIRE(source.ragdoll.bones.size() == 2);
   CHECK(source.ragdoll.bones[1].muscleStrength == 0.25f);

   // Saved, it is a version 2 file, with today's names.
   const std::string text = pk::WriteRagdollSource(source);
   CHECK(text.find(R"("version": 2)") != std::string::npos);
   CHECK(text.find("powered") == std::string::npos);
   CHECK(pk::ParseRagdollSource(text) == source);
}


TEST_CASE("Ragdoll files that are not, or are of fields of the wrong type, are rejected", "[asset][ragdoll]") {
   const auto parse = [](const std::string& bones) {
      return pk::ParseRagdollSource(std::format(R"({{"format": "Pikzel Ragdoll", "version": 2, "bones": {}}})", bones));
   };
   CHECK_THROWS_AS(pk::ParseRagdollSource("not json"), std::runtime_error);
   CHECK_THROWS_AS(pk::ParseRagdollSource(R"({"format": "Pikzel Bone Mask", "version": 1})"), std::runtime_error);
   CHECK_THROWS_AS(pk::ParseRagdollSource(R"({"format": "Pikzel Ragdoll", "version": 3})"), std::runtime_error);
   CHECK_THROWS_AS(pk::ParseRagdollSource(R"({"format": "Pikzel Ragdoll"})"), std::runtime_error);
   CHECK_THROWS_AS(pk::ParseRagdollSource(R"({"format": "Pikzel Ragdoll", "version": 2, "skeleton": "nonsense"})"), std::runtime_error);
   CHECK_THROWS_AS(pk::ParseRagdollSource(R"({"format": "Pikzel Ragdoll", "version": 2, "jointFriction": "lots"})"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"({"name": "Hips"})"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"([{"shape": "capsule"}])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"([{"name": "Hips", "shape": "cylinder"}])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"([{"name": "Hips", "radius": "big"}])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"([{"name": "Hips", "center": [0, 1]}])"), std::runtime_error);
   // The root has nothing to be constrained to; every other bone must say how it is held.
   CHECK_THROWS_AS(parse(R"([{"name": "Hips", "constraint": {"kind": "ball"}}])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"([{"name": "Hips"}, {"name": "Spine", "parent": "Hips"}])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"([{"name": "Hips"}, {"name": "Spine", "parent": "Hips", "constraint": {"kind": "slider"}}])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"([{"name": "Hips"}, {"name": "Spine", "parent": "Hips", "constraint": [1]}])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"([{"name": "Hips", "relaxedRotation": [0, 0, 0, 1]}])"), std::runtime_error);
   CHECK_THROWS_AS(parse(R"([{"name": "Hips"}, {"name": "Spine", "parent": "Hips", "constraint": {"kind": "ball", "coneAxis": [0, 1]}}])"), std::runtime_error);
}


TEST_CASE("Ragdolls with bad bones, parents, sizes or limits are rejected", "[asset][ragdoll]") {
   SECTION("Two bones for one joint") {
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[4].joint = "LeftUpLeg";
      });
   }
   SECTION("A bone with no joint") {
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[2].joint.clear();
      });
   }
   SECTION("A parent that is not a bone") {
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[2].parent = "Neck";
      });
   }
   SECTION("A parent declared after its child") {
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         std::swap(ragdoll.bones[3], ragdoll.bones[4]);
      });
   }
   SECTION("A bone that is its own parent") {
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[4].parent = "LeftLeg";
      });
   }
   SECTION("A cycle") {
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[3].parent = "LeftLeg";
         ragdoll.bones[4].parent = "LeftUpLeg";
      });
   }
   SECTION("Two roots") {
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[3].parent.clear();
      });
   }
   SECTION("A root that is not first") {
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         std::swap(ragdoll.bones[0], ragdoll.bones[1]);
      });
   }
   SECTION("Non-positive sizes and densities") {
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[0].shape.radius = 0.0f;
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[0].shape.halfLength = -0.1f;
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[0].shape.density = 0.0f;
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[1].shape.halfExtents[2] = 0.0f;
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[2].shape.radius = -1.0f;
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[2].shape.radius = std::numeric_limits<float>::infinity();
      });
   }
   SECTION("Zero axes") {
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[0].shape.axis = {0.0f, 0.0f, 0.0f};
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[1].shape.rotation = {0.0f, 0.0f, 0.0f, 0.0f};
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[4].constraint.axis = {0.0f, 0.0f, 0.0f};
      });
   }
   SECTION("Negative springs, frictions and soft limits") {
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.relaxedHertz = -1.0f;
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.relaxedDampingRatio = -0.5f;
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.limitFriction = -1.0f;
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.softLimitAngle = -0.1f;
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.muscleHertz = -1.0f;
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.muscleDampingRatio = s_NaN;
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[2].muscleStrength = -0.5f;
      });
   }
   SECTION("Bad cone axes and relaxed rotations") {
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[3].constraint.coneAxis = std::array{0.0f, 0.0f, 0.0f};
      });
      // A cone that leaves the bind pose outside it.
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[3].constraint.coneAxis = std::array{0.0f, 0.0f, 1.0f};
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[4].relaxedRotation = {0.0f, 0.0f, 0.0f, 0.0f};
      });
   }
   SECTION("Negative joint friction") {
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.jointFriction = -1.0f;
      });
   }
   SECTION("Limits outside Box3D's ranges, or upside down") {
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[1].constraint.coneAngle = -0.1f;
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[1].constraint.coneAngle = 2.0f;
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[1].constraint.lowerTwistAngle = -std::numbers::pi_v<float>;
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[1].constraint.upperTwistAngle = std::numbers::pi_v<float>;
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[1].constraint.lowerTwistAngle = 0.6f;
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[4].constraint.upperAngle = 3.12f;
      });
      CheckRejected([](pk::RagdollDefinition& ragdoll) {
         ragdoll.bones[4].constraint.lowerAngle = 2.5f;
      });
   }
}


TEST_CASE("Ragdolls check only the fields their shape and constraint use", "[asset][ragdoll]") {
   pk::RagdollSource source = MakeRagdoll();
   // A sphere has no axis or length, and a hinge no cone or twist; the root no constraint at all.
   source.ragdoll.bones[2].shape.axis = {0.0f, 0.0f, 0.0f};
   source.ragdoll.bones[2].shape.halfLength = -1.0f;
   source.ragdoll.bones[4].constraint.coneAngle = 10.0f;
   source.ragdoll.bones[0].constraint.axis = {0.0f, 0.0f, 0.0f};
   source.ragdoll.bones[0].relaxedRotation = {0.0f, 0.0f, 0.0f, 0.0f};
   source.ragdoll.bones[4].constraint.coneAxis = std::array{0.0f, 0.0f, 0.0f};
   CHECK_NOTHROW(pk::CheckRagdollDefinition(source.ragdoll));
}


TEST_CASE("Ragdoll assets round-trip through compiled asset files, and damaged ones are rejected", "[asset][ragdoll]") {
   pk::RagdollSource source = MakeRagdoll();
   // Unused fields are kept too, as the editor keeps them when a shape's type changes.
   source.ragdoll.bones[2].shape.halfExtents = {0.3f, 0.2f, 0.1f};
   const pk::RagdollAsset asset{.name = "Humanoid", .skeleton = source.skeleton, .ragdoll = source.ragdoll};
   const std::vector<std::byte> data = pk::SerializeAsset(s_Id, asset);
   const pk::RagdollAsset loaded = pk::DeserializeAsset<pk::RagdollAsset>(data, s_Id);
   CHECK(loaded.name == "Humanoid");
   CHECK(loaded.skeleton == source.skeleton);
   CHECK(loaded.ragdoll == source.ragdoll);

   CHECK_THROWS_AS(pk::DeserializeAsset<pk::BoneMaskAsset>(data, s_Id), std::runtime_error);
   std::vector<std::byte> truncated = data;
   truncated.pop_back();
   CHECK_THROWS_AS(pk::DeserializeAsset<pk::RagdollAsset>(truncated, s_Id), std::runtime_error);

   // A ragdoll that would not build is reported as corrupt, rather than handed to physics.
   pk::RagdollAsset bad = asset;
   bad.ragdoll.bones[4].constraint.upperAngle = s_NaN;
   CHECK_THROWS_AS(pk::DeserializeAsset<pk::RagdollAsset>(pk::SerializeAsset(s_Id, bad), s_Id), std::runtime_error);
}


TEST_CASE("Errors in a ragdoll bone's constraint name the bone and the field", "[asset][ragdoll]") {
   const auto parse = [](const std::string& constraint) {
      return pk::ParseRagdollSource(std::format(R"({{"format": "Pikzel Ragdoll", "version": 2, "bones": [{{"name": "Hips"}}, {{"name": "Spine", "parent": "Hips", "constraint": {}}}]}})", constraint));
   };
   CHECK_THROWS_WITH(parse(R"({"coneAngle": "wide"})"), "'coneAngle' of the constraint of bone 'Spine' must be a number");
   CHECK_THROWS_WITH(parse(R"({"axis": [0, 1]})"), "'axis' of the constraint of bone 'Spine' must be an array of 3 numbers");
   CHECK_THROWS_WITH(parse(R"({"kind": "slider"})"), "'kind' of the constraint of bone 'Spine' is 'slider', which is not one this engine knows");
   CHECK_THROWS_WITH(parse("[1]"), "the constraint of bone 'Spine' must be an object");
}
