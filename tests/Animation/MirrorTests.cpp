#include "Pikzel/Animation/Blend.h"
#include "Pikzel/Animation/Mirror.h"
#include "Pikzel/Animation/Skeleton.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <array>
#include <cmath>
#include <numbers>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-5f;


rtm::vqvf
Make(const rtm::quatf rotation, const float x, const float y, const float z) {
   return rtm::vqv_set(rotation, rtm::vector_set(x, y, z), rtm::vector_set(1.0f));
}


rtm::quatf
Rotation(const float x, const float y, const float z, const float angle) {
   return rtm::quat_from_axis_angle(rtm::vector_normalize3(rtm::vector_set(x, y, z)), angle);
}


void
CheckVector3(const rtm::vector4f& actual, const float x, const float y, const float z) {
   CHECK_THAT(rtm::vector_get_x(actual), WithinAbs(x, s_Tolerance));
   CHECK_THAT(rtm::vector_get_y(actual), WithinAbs(y, s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(actual), WithinAbs(z, s_Tolerance));
}


void
CheckRotation(const rtm::quatf actual, const rtm::quatf expected) {
   CHECK_THAT(std::abs(rtm::vector_dot(rtm::quat_to_vector(actual), rtm::quat_to_vector(expected))), WithinAbs(1.0f, s_Tolerance));
}


// A body standing at the origin, facing +z: a spine, two arms with a hand each, and two feet.
// The right arm's axes are turned half a turn about y from the left's, as rigs often have them,
// so that its child sits along its +x as the left hand does, yet on the other side.
pk::Skeleton
MakeBody() {
   const float half = std::numbers::pi_v<float>;
   return pk::Skeleton(
      {"root", "spine", "arm_l", "hand_l", "arm_r", "hand_r", "LeftFoot", "RightFoot"},
      {pk::NoParent, 0, 1, 2, 1, 4, 0, 0},
      {
         Make(rtm::quat_identity(), 0.0f, 0.0f, 0.0f),
         Make(rtm::quat_identity(), 0.0f, 1.0f, 0.0f),
         Make(rtm::quat_identity(), 0.2f, 0.0f, 0.0f),
         Make(rtm::quat_identity(), 0.5f, 0.0f, 0.0f),
         Make(Rotation(0.0f, 1.0f, 0.0f, half), -0.2f, 0.0f, 0.0f),
         Make(rtm::quat_identity(), 0.5f, 0.0f, 0.0f),
         Make(rtm::quat_identity(), 0.1f, 0.0f, 0.0f),
         Make(rtm::quat_identity(), -0.1f, 0.0f, 0.0f),
      }
   );
}

}


TEST_CASE("A skeleton pairs its joints with their mirror partners by name", "[animation][mirror]") {
   const pk::Skeleton body = MakeBody();
   CHECK(std::vector(body.GetMirrorJoints().begin(), body.GetMirrorJoints().end()) == std::vector<uint16_t>{0, 1, 4, 5, 2, 3, 7, 6});

   // A side with no partner is its own; so are names that only look like a side.
   const pk::Skeleton lopsided({"root", "arm_l", "Left", "L"}, {pk::NoParent, 0, 0, 0}, std::vector<rtm::vqvf>(4, rtm::vqv_identity()));
   CHECK(std::vector(lopsided.GetMirrorJoints().begin(), lopsided.GetMirrorJoints().end()) == std::vector<uint16_t>{0, 1, 2, 3});

   // Named for a side with no partner: arm_l, and Left (which would pair with Right). L is too
   // short to be a side, and the paired body has none.
   CHECK(lopsided.FindUnpairedJoints() == std::vector<uint16_t>{1, 2});
   CHECK(body.FindUnpairedJoints().empty());
}


TEST_CASE("A transform mirrored across x = 0 goes the other way and turns the other way", "[animation][mirror]") {
   const rtm::vqvf step = Make(Rotation(0.0f, 1.0f, 0.0f, 0.5f), 1.0f, 2.0f, 3.0f);
   const rtm::vqvf mirrored = pk::MirrorTransform(step);
   CheckVector3(mirrored.translation, -1.0f, 2.0f, 3.0f);
   CheckRotation(mirrored.rotation, Rotation(0.0f, 1.0f, 0.0f, -0.5f));
   // A tilt about x, forwards, is the same on both sides.
   CheckRotation(pk::MirrorTransform(Make(Rotation(1.0f, 0.0f, 0.0f, 0.3f), 0.0f, 0.0f, 0.0f)).rotation, Rotation(1.0f, 0.0f, 0.0f, 0.3f));
}


TEST_CASE("A mirrored pose puts each joint where its partner's mirror image was", "[animation][mirror]") {
   const pk::Skeleton body = MakeBody();
   std::vector<rtm::vqvf> pose(body.GetRestPose().begin(), body.GetRestPose().end());
   // Turned a little to the left, the left arm raised to point up and the right a little
   // forwards, and stepped to the right.
   pose[0] = Make(rtm::quat_identity(), -0.3f, 0.0f, 0.1f);
   pose[1].rotation = Rotation(0.0f, 1.0f, 0.0f, 0.4f);
   pose[2].rotation = Rotation(0.0f, 0.0f, 1.0f, std::numbers::pi_v<float> / 2.0f);
   pose[4].rotation = rtm::quat_mul(Rotation(0.0f, 1.0f, 0.0f, 0.3f), pose[4].rotation);
   const std::vector<rtm::vqvf> original = pose;

   std::vector<rtm::vqvf> scratch(2 * body.GetJointCount());
   pk::MirrorPose(body, pose, scratch);

   std::vector<rtm::vqvf> before(body.GetJointCount());
   std::vector<rtm::vqvf> after(body.GetJointCount());
   pk::LocalToModel(body, original, before);
   pk::LocalToModel(body, pose, after);
   const std::span<const uint16_t> partners = body.GetMirrorJoints();
   for (uint32_t i = 0; i < body.GetJointCount(); ++i) {
      INFO("Joint " << body.GetJointNames()[i]);
      const rtm::vector4f expected = before[partners[i]].translation;
      CheckVector3(after[i].translation, -rtm::vector_get_x(expected), rtm::vector_get_y(expected), rtm::vector_get_z(expected));
   }
   // The raised left hand is now the right, above the right shoulder.
   CHECK(rtm::vector_get_y(after[5].translation) > 1.4f);
   // The spine turns the other way.
   CheckRotation(after[1].rotation, Rotation(0.0f, 1.0f, 0.0f, -0.4f));

   // Mirrored twice, the pose is as it was.
   pk::MirrorPose(body, pose, scratch);
   for (uint32_t i = 0; i < body.GetJointCount(); ++i) {
      INFO("Joint " << body.GetJointNames()[i]);
      CheckVector3(pose[i].translation, rtm::vector_get_x(original[i].translation), rtm::vector_get_y(original[i].translation), rtm::vector_get_z(original[i].translation));
      CheckRotation(pose[i].rotation, original[i].rotation);
   }
}


TEST_CASE("A mirrored additive pose adds the mirror image of what it added", "[animation][mirror]") {
   const pk::Skeleton body = MakeBody();
   const std::span<const rtm::vqvf> rest = body.GetRestPose();
   // The left arm raised and the spine turned, as differences from the rest pose.
   std::vector<rtm::vqvf> posed(rest.begin(), rest.end());
   posed[1].rotation = Rotation(0.0f, 1.0f, 0.0f, 0.4f);
   posed[2].rotation = Rotation(0.0f, 0.0f, 1.0f, std::numbers::pi_v<float> / 2.0f);
   std::vector<rtm::vqvf> additive(body.GetJointCount());
   for (uint32_t i = 0; i < body.GetJointCount(); ++i) {
      additive[i] = rtm::vqv_set(rtm::quat_mul(rtm::quat_conjugate(rest[i].rotation), posed[i].rotation), rtm::vector_sub(posed[i].translation, rest[i].translation), rtm::vector_set(1.0f));
   }

   std::vector<rtm::vqvf> scratch(2 * body.GetJointCount());
   pk::MirrorAdditivePose(body, additive, scratch);
   pk::MirrorPose(body, posed, scratch);

   // Added to the rest pose, it gives the mirrored pose.
   std::vector<rtm::vqvf> added(body.GetJointCount());
   pk::ApplyAdditive(rest, additive, 1.0f, {}, added);
   for (uint32_t i = 0; i < body.GetJointCount(); ++i) {
      INFO("Joint " << body.GetJointNames()[i]);
      CheckVector3(added[i].translation, rtm::vector_get_x(posed[i].translation), rtm::vector_get_y(posed[i].translation), rtm::vector_get_z(posed[i].translation));
      CheckRotation(added[i].rotation, posed[i].rotation);
   }
   // Joints it left alone still add nothing: the left arm, now the right's to raise, and the feet.
   CheckRotation(additive[2].rotation, rtm::quat_identity());
   CheckRotation(additive[6].rotation, rtm::quat_identity());
   CheckVector3(additive[6].translation, 0.0f, 0.0f, 0.0f);
}
