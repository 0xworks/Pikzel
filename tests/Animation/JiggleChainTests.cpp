#include "Pikzel/Animation/JiggleChain.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

// The jiggle chain solver on its own (see Animation/JiggleChain.h): points in world space, with
// no skeleton.

namespace {

// Four bones of 10 cm, pointing along +X from the origin: a tail held straight out.
std::vector<rtm::vector4f>
MakeStraightBones() {
   return std::vector<rtm::vector4f>(4, rtm::vector_set(0.1f, 0.0f, 0.0f));
}


pk::JiggleSettings
MakeWeightless() {
   return {.gravity = rtm::vector_zero()};
}


// Where each bone of a chain at rest would end.
std::vector<rtm::vector4f>
FindAnimatedEnds(const rtm::vector4f& root, const std::vector<rtm::vector4f>& bones) {
   std::vector<rtm::vector4f> ends;
   rtm::vector4f point = root;
   for (const rtm::vector4f& bone : bones) {
      point = rtm::vector_add(point, bone);
      ends.push_back(point);
   }
   return ends;
}


void
CheckBoneLengths(const pk::JiggleChainState& state, const rtm::vector4f& root, const std::vector<rtm::vector4f>& bones) {
   rtm::vector4f parent = root;
   for (std::size_t bone = 0; bone < bones.size(); ++bone) {
      CHECK_THAT(rtm::vector_distance3(state.positions[bone], parent), WithinAbs(rtm::vector_length3(bones[bone]), 1e-4f));
      parent = state.positions[bone];
   }
}


// The root of a chain swaying side to side along Z, 10 cm either way, once a second.
rtm::vector4f
SwayingRoot(const float time) {
   return rtm::vector_set(0.0f, 0.0f, 0.1f * std::sin(2.0f * std::numbers::pi_v<float> * time));
}


// The tip of a swaying chain after a second, simulated at frameRate frames a second.
rtm::vector4f
SimulateSway(const int frameRate) {
   const std::vector<rtm::vector4f> bones = MakeStraightBones();
   pk::JiggleChainState state;
   pk::ResetJiggleChain(state, SwayingRoot(0.0f), bones);
   const float frameTime = 1.0f / static_cast<float>(frameRate);
   for (int frame = 1; frame <= frameRate; ++frame) {
      pk::StepJiggleChain(state, SwayingRoot(static_cast<float>(frame) * frameTime), bones, {}, pk::JiggleSettings{}, frameTime);
   }
   return state.positions.back();
}

}


TEST_CASE("A jiggle chain at rest stays in its animated pose", "[animation][jiggle]") {
   const std::vector<rtm::vector4f> bones = MakeStraightBones();
   const rtm::vector4f root = rtm::vector_set(1.0f, 2.0f, 3.0f);
   pk::JiggleChainState state;
   pk::ResetJiggleChain(state, root, bones);
   for (int frame = 0; frame < 120; ++frame) {
      pk::StepJiggleChain(state, root, bones, {}, MakeWeightless(), 1.0f / 60.0f);
   }
   const std::vector<rtm::vector4f> animated = FindAnimatedEnds(root, bones);
   for (std::size_t bone = 0; bone < bones.size(); ++bone) {
      CHECK(rtm::vector_distance3(state.positions[bone], animated[bone]) < 1e-5f);
   }
}


TEST_CASE("A jiggle chain sags under gravity and settles, keeping its bones' lengths", "[animation][jiggle]") {
   const std::vector<rtm::vector4f> bones = MakeStraightBones();
   const rtm::vector4f root = rtm::vector_zero();
   pk::JiggleChainState state;
   pk::ResetJiggleChain(state, root, bones);
   const pk::JiggleSettings settings{.dampingRatio = 0.5f};
   for (int frame = 0; frame < 600; ++frame) {
      pk::StepJiggleChain(state, root, bones, {}, settings, 1.0f / 60.0f);
   }
   CheckBoneLengths(state, root, bones);
   // Each particle sags further than the one before it, as its spring is softer.
   float previousY = 0.0f;
   for (const rtm::vector4f& position : state.positions) {
      CHECK(rtm::vector_get_y(position) < previousY);
      previousY = rtm::vector_get_y(position);
   }
   for (const rtm::vector4f& velocity : state.velocities) {
      CHECK(rtm::vector_length3(velocity) < 1e-3f);
   }
}


TEST_CASE("A jiggle chain lags behind a moving root and settles back when it stops", "[animation][jiggle]") {
   const std::vector<rtm::vector4f> bones = MakeStraightBones();
   pk::JiggleChainState state;
   pk::ResetJiggleChain(state, rtm::vector_zero(), bones);
   const float frameTime = 1.0f / 60.0f;

   // Setting off along +Z at 2 m/s, the tip trails behind, towards −Z of its target. (It is the
   // setting off that swings it: at a steady speed, it would swing back into place.)
   rtm::vector4f root = rtm::vector_zero();
   for (int frame = 0; frame < 5; ++frame) {
      root = rtm::vector_add(root, rtm::vector_set(0.0f, 0.0f, 2.0f * frameTime));
      pk::StepJiggleChain(state, root, bones, {}, MakeWeightless(), frameTime);
   }
   CheckBoneLengths(state, root, bones);
   CHECK(rtm::vector_get_z(state.positions.back()) < rtm::vector_get_z(root) - 0.01f);

   // Stopped, it swings back into the animated pose.
   for (int frame = 0; frame < 600; ++frame) {
      pk::StepJiggleChain(state, root, bones, {}, MakeWeightless(), frameTime);
   }
   const std::vector<rtm::vector4f> animated = FindAnimatedEnds(root, bones);
   CHECK(rtm::vector_distance3(state.positions.back(), animated.back()) < 1e-3f);
}


TEST_CASE("A jiggle chain settles about as fast however many bones it has", "[animation][jiggle]") {
   // A chain 40 cm long, of boneCount equal bones, set off sideways and stopped dead: how long
   // after the stop until its tip is back within 2 mm of its animated place for good.
   const auto findSettleTime = [](const int boneCount) {
      const std::vector<rtm::vector4f> bones(boneCount, rtm::vector_set(0.4f / static_cast<float>(boneCount), 0.0f, 0.0f));
      pk::JiggleChainState state;
      pk::ResetJiggleChain(state, rtm::vector_zero(), bones);
      const pk::JiggleSettings settings{.gravity = rtm::vector_zero(), .frequency = 2.0f, .dampingRatio = 0.4f};
      const float frameTime = 1.0f / 60.0f;
      rtm::vector4f root = rtm::vector_zero();
      for (int frame = 0; frame < 10; ++frame) {
         root = rtm::vector_add(root, rtm::vector_set(0.0f, 0.0f, 2.0f * frameTime));
         pk::StepJiggleChain(state, root, bones, {}, settings, frameTime);
      }
      const rtm::vector4f tip = FindAnimatedEnds(root, bones).back();
      float settleTime = 0.0f;
      for (int frame = 1; frame <= 600; ++frame) {
         pk::StepJiggleChain(state, root, bones, {}, settings, frameTime);
         if (rtm::vector_distance3(state.positions.back(), tip) > 2e-3f) {
            settleTime = static_cast<float>(frame) * frameTime;
         }
      }
      return settleTime;
   };
   const float single = findSettleTime(1);
   CHECK(single > 0.2f);
   CHECK(findSettleTime(3) < 1.5f * single);
   CHECK(findSettleTime(5) < 1.5f * single);
   CHECK(findSettleTime(8) < 1.5f * single);
}


TEST_CASE("A jiggle chain moves much the same whatever the frame rate", "[animation][jiggle]") {
   const rtm::vector4f at30 = SimulateSway(30);
   const rtm::vector4f at60 = SimulateSway(60);
   const rtm::vector4f at144 = SimulateSway(144);
   // The tip sways by centimetres; the frame rates agree to a few millimetres.
   CHECK(rtm::vector_distance3(at30, at144) < 5e-3f);
   CHECK(rtm::vector_distance3(at60, at144) < 5e-3f);
}


TEST_CASE("A jiggle chain swings no further than its maximum angle", "[animation][jiggle]") {
   // Pointing straight up, with gravity strong enough to fold it over were it not limited.
   const std::vector<rtm::vector4f> bones(3, rtm::vector_set(0.0f, 0.1f, 0.0f));
   const rtm::vector4f root = rtm::vector_zero();
   pk::JiggleChainState state;
   pk::ResetJiggleChain(state, root, bones);
   const float maxAngle = 0.3f;
   const pk::JiggleSettings settings{.gravity = rtm::vector_set(50.0f, 0.0f, 0.0f), .frequency = 0.5f, .maxAngle = maxAngle};
   for (int frame = 0; frame < 300; ++frame) {
      pk::StepJiggleChain(state, root, bones, {}, settings, 1.0f / 60.0f);
   }
   // The first bone is measured from its animated direction; each later one from its parent's.
   rtm::vector4f parent = root;
   rtm::vector4f parentDirection = rtm::vector_set(0.0f, 1.0f, 0.0f);
   for (const rtm::vector4f& position : state.positions) {
      const rtm::vector4f direction = rtm::vector_normalize3(rtm::vector_sub(position, parent));
      CHECK(std::acos(std::clamp(static_cast<float>(rtm::vector_dot3(direction, parentDirection)), -1.0f, 1.0f)) <= maxAngle + 1e-3f);
      parent = position;
      parentDirection = direction;
   }
   // And it did swing, as far as allowed.
   CHECK(rtm::vector_get_x(state.positions.back()) > 0.1f);
}


TEST_CASE("A jiggle chain is kept out of its colliders", "[animation][jiggle]") {
   // Hanging straight down from the origin, beside a sphere it swings into as the root moves away.
   const std::vector<rtm::vector4f> bones(4, rtm::vector_set(0.0f, -0.1f, 0.0f));
   pk::JiggleChainState state;
   pk::ResetJiggleChain(state, rtm::vector_zero(), bones);
   const pk::JiggleSettings settings{.radius = 0.02f};
   const pk::JiggleCollider collider{.start = rtm::vector_set(-0.15f, -0.3f, 0.0f), .end = rtm::vector_set(-0.15f, -0.3f, 0.0f), .radius = 0.1f};
   const float frameTime = 1.0f / 60.0f;
   rtm::vector4f root = rtm::vector_zero();
   for (int frame = 0; frame < 60; ++frame) {
      if (frame < 10) {
         root = rtm::vector_add(root, rtm::vector_set(0.03f, 0.0f, 0.0f));
      }
      pk::StepJiggleChain(state, root, bones, {&collider, 1}, settings, frameTime);
      for (const rtm::vector4f& position : state.positions) {
         CHECK(rtm::vector_distance3(position, collider.start) >= collider.radius + settings.radius - 1e-3f);
      }
   }
}


TEST_CASE("A jiggle chain is posed from its particles, at its animated bones' lengths", "[animation][jiggle]") {
   const std::vector<rtm::vector4f> bones = MakeStraightBones();
   const rtm::vector4f root = rtm::vector_zero();
   pk::JiggleChainState state;
   pk::ResetJiggleChain(state, root, bones);
   for (int frame = 0; frame < 30; ++frame) {
      pk::StepJiggleChain(state, root, bones, {}, pk::JiggleSettings{}, 1.0f / 60.0f);
   }
   std::vector<rtm::quatf> swings(bones.size());
   std::vector<rtm::vector4f> ends(bones.size());

   SECTION("At full weight each bone points at its particle") {
      pk::PoseJiggleChain(state, root, bones, 1.0f, swings, ends);
      rtm::vector4f parent = root;
      for (std::size_t bone = 0; bone < bones.size(); ++bone) {
         CHECK(rtm::vector_distance3(ends[bone], state.positions[bone]) < 1e-4f);
         // The swing turns the animated bone onto it.
         const rtm::vector4f swung = rtm::vector_add(parent, rtm::quat_mul_vector3(bones[bone], swings[bone]));
         CHECK(rtm::vector_distance3(swung, ends[bone]) < 1e-4f);
         parent = ends[bone];
      }
   }

   SECTION("At no weight the chain is as animated") {
      pk::PoseJiggleChain(state, root, bones, 0.0f, swings, ends);
      const std::vector<rtm::vector4f> animated = FindAnimatedEnds(root, bones);
      for (std::size_t bone = 0; bone < bones.size(); ++bone) {
         CHECK(rtm::vector_distance3(ends[bone], animated[bone]) < 1e-5f);
         CHECK(rtm::quat_near_identity(swings[bone], 1e-5f));
      }
   }
}
