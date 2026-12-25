#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/JiggleBones.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/JiggleSystem.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/World.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

// The JiggleBones component and the JiggleSystem (see Scene/JiggleSystem.h), run through World,
// as a game runs them.

namespace {

constexpr float FrameTime = 1.0f / 60.0f;

const pk::AssetId s_SkeletonId{.High = 12, .Low = 1};

// Joint indices of MakeTailed's skeleton.
constexpr uint16_t s_Hips = 1;
constexpr uint16_t s_Tail1 = 2;
constexpr uint16_t s_Tail2 = 3;
constexpr uint16_t s_Tail3 = 4;
constexpr uint16_t s_Head = 5;


rtm::vqvf
Offset(const float x, const float y, const float z) {
   return rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(x, y, z), rtm::vector_set(1.0f));
}


// Hips a metre up, a tail of three joints straight out behind them along −Z, and a head above.
pk::Skeleton
MakeTailed() {
   return pk::Skeleton({"Root", "Hips", "Tail1", "Tail2", "Tail3", "Head"}, {pk::NoParent, 0, 1, 2, 3, 1}, {
                                                                                                              Offset(0.0f, 0.0f, 0.0f),
                                                                                                              Offset(0.0f, 1.0f, 0.0f),
                                                                                                              Offset(0.0f, 0.0f, -0.1f),
                                                                                                              Offset(0.0f, 0.0f, -0.15f),
                                                                                                              Offset(0.0f, 0.0f, -0.15f),
                                                                                                              Offset(0.0f, 0.6f, 0.0f),
                                                                                                           });
}


pk::JiggleBones
MakeTail(const float gravityScale = 0.0f) {
   return {.Chains = {{.Start = "Tail1", .End = "Tail3", .GravityScale = gravityScale}}};
}


// A world with a tailed character standing in its rest pose at its origin, with JiggleBones.
struct JiggleFixture {
   JiggleFixture() {
      assets.Add(s_SkeletonId, pk::SkeletonAsset{.name = "Tailed", .skeleton = MakeTailed()});
   }

   pk::JobPool backgroundJobs{{.name = "Background worker", .threadCount = 1}};
   pk::AssetManager assets{{}, backgroundJobs};
   pk::JobPool jobs{{.threadCount = 2}};
   pk::World world{assets, jobs, {}};
   pk::Scene scene{uint64_t{1}};
   pk::Entity character;

   void Start(const pk::JiggleBones& jiggle = MakeTail()) {
      character = scene.CreateEntity("Character");
      scene.Add<pk::Animator>(character);
      scene.Add<pk::SkeletonPose>(character, pk::SkeletonPose{.Skeleton = s_SkeletonId});
      scene.Add<pk::JiggleBones>(character, jiggle);
      world.SetScene(std::move(scene));
   }

   void Run(const int frameCount) {
      for (int frame = 0; frame < frameCount; ++frame) {
         world.Update({}, FrameTime);
      }
   }

   // Gives the asset another skeleton, as reimporting its model does.
   void Reimport(pk::Skeleton skeleton) {
      assets.Add(s_SkeletonId, pk::SkeletonAsset{.name = "Tailed", .skeleton = std::move(skeleton)});
      world.InvalidateAssets(std::array{s_SkeletonId});
   }

   void Move(const rtm::vector4f& by) {
      pk::Transform& transform = world.GetScene().Get<pk::Transform>(character);
      transform.Translation = rtm::vector_add(transform.Translation, by);
   }

   const std::vector<rtm::vqvf>& GetPose() {
      return world.GetScene().Get<pk::SkeletonPose>(character).ModelPose;
   }

   rtm::vector4f GetJoint(const uint16_t joint) {
      return GetPose()[joint].translation;
   }
};


void
CheckAtRest(JiggleFixture& fixture) {
   const pk::Skeleton skeleton = MakeTailed();
   std::vector<rtm::vqvf> rest(skeleton.GetJointCount());
   for (uint16_t joint = 0; joint < skeleton.GetJointCount(); ++joint) {
      const uint16_t up = skeleton.GetParents()[joint];
      rest[joint] = up == pk::NoParent ? skeleton.GetRestPose()[joint] : rtm::vqv_mul(skeleton.GetRestPose()[joint], rest[up]);
   }
   for (uint16_t joint = 0; joint < skeleton.GetJointCount(); ++joint) {
      CHECK(rtm::vector_distance3(fixture.GetJoint(joint), rest[joint].translation) < 1e-4f);
   }
}

}


TEST_CASE("A jiggle chain on a character standing still stays where the animation put it", "[scene][jiggle]") {
   JiggleFixture fixture;
   fixture.Start();
   fixture.Run(60);
   CheckAtRest(fixture);
}


TEST_CASE("A jiggle chain sags under gravity, keeping its bones' lengths, and the rest of the body stays", "[scene][jiggle]") {
   JiggleFixture fixture;
   fixture.Start(MakeTail(1.0f));
   fixture.Run(300);
   CHECK(rtm::vector_get_y(fixture.GetJoint(s_Tail3)) < rtm::vector_get_y(fixture.GetJoint(s_Tail2)));
   CHECK(rtm::vector_get_y(fixture.GetJoint(s_Tail2)) < 1.0f);
   CHECK_THAT(rtm::vector_distance3(fixture.GetJoint(s_Tail2), fixture.GetJoint(s_Tail1)), WithinAbs(0.15f, 1e-4f));
   CHECK_THAT(rtm::vector_distance3(fixture.GetJoint(s_Tail3), fixture.GetJoint(s_Tail2)), WithinAbs(0.15f, 1e-4f));
   // The tail's first joint is pinned to the hips, and the head is not in the chain.
   CHECK(rtm::vector_distance3(fixture.GetJoint(s_Tail1), rtm::vector_set(0.0f, 1.0f, -0.1f)) < 1e-5f);
   CHECK(rtm::vector_distance3(fixture.GetJoint(s_Head), rtm::vector_set(0.0f, 1.6f, 0.0f)) < 1e-5f);
   // The joints are turned to point down their bones, not only moved.
   const rtm::vector4f along = rtm::quat_mul_vector3(rtm::vector_set(0.0f, 0.0f, -1.0f), fixture.GetPose()[s_Tail2].rotation);
   CHECK(rtm::vector_dot3(along, rtm::vector_normalize3(rtm::vector_sub(fixture.GetJoint(s_Tail3), fixture.GetJoint(s_Tail2)))) > 0.999f);
}


TEST_CASE("A jiggle chain trails behind a character that sets off, and settles back", "[scene][jiggle]") {
   JiggleFixture fixture;
   fixture.Start();
   fixture.Run(1);
   // Setting off along +X, the tail's tip is left behind, towards −X of the character. The
   // springs are damped relative to where they are pulled, so it is acceleration that swings
   // the tail, not speed: at a steady speed it swings back into place.
   for (int frame = 0; frame < 5; ++frame) {
      fixture.Move(rtm::vector_set(2.0f * FrameTime, 0.0f, 0.0f));
      fixture.Run(1);
   }
   CHECK(rtm::vector_get_x(fixture.GetJoint(s_Tail3)) < -0.01f);
   CHECK_THAT(rtm::vector_get_x(fixture.GetJoint(s_Tail1)), WithinAbs(0.0f, 1e-5f));
   for (int frame = 0; frame < 300; ++frame) {
      fixture.Move(rtm::vector_set(2.0f * FrameTime, 0.0f, 0.0f));
      fixture.Run(1);
   }
   CheckAtRest(fixture);
}


TEST_CASE("A jiggle chain on a teleported character starts again at rest", "[scene][jiggle]") {
   JiggleFixture fixture;
   fixture.Start();
   fixture.Run(1);
   fixture.Move(rtm::vector_set(5.0f, 0.0f, 0.0f));
   fixture.Run(1);
   CheckAtRest(fixture);
}


TEST_CASE("Jiggle bones blend by their weight, and do nothing at none", "[scene][jiggle]") {
   JiggleFixture fixture;
   pk::JiggleBones jiggle = MakeTail(1.0f);
   jiggle.Weight = 0.0f;
   fixture.Start(jiggle);
   fixture.Run(60);
   CheckAtRest(fixture);
}


TEST_CASE("Jiggle bones move while the scene is previewed", "[scene][jiggle]") {
   JiggleFixture fixture;
   fixture.world.SetSimulating(false);
   fixture.Start(MakeTail(1.0f));
   fixture.Run(60);
   CHECK(rtm::vector_get_y(fixture.GetJoint(s_Tail3)) < 0.99f);
}


TEST_CASE("Jiggle bones report each collider's joint, which its ends are offsets from", "[scene][jiggle]") {
   JiggleFixture fixture;
   pk::JiggleBones jiggle = MakeTail();
   jiggle.Colliders = {{.Joint = "Head", .Start = {0.1f, 0.0f, 0.0f}, .End = {0.1f, 0.2f, 0.0f}, .Radius = 0.05f}};
   fixture.Start(jiggle);
   // The character turned a quarter turn about Y and moved, so that the joint's world transform
   // differs from its model space one.
   pk::Transform& transform = fixture.world.GetScene().Get<pk::Transform>(fixture.character);
   transform.Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 1.5707963f);
   transform.Translation = rtm::vector_set(2.0f, 0.0f, 0.0f);
   fixture.world.GetScene().UpdateWorldTransforms();
   fixture.Run(1);

   const pk::JiggleDebug debug = fixture.world.GetJiggle().Inspect(fixture.world.GetScene(), fixture.character);
   REQUIRE(debug.colliderJoints.size() == 1);
   REQUIRE(debug.colliders.size() == 1);
   const pk::Transform& joint = debug.colliderJoints[0];
   CHECK(rtm::vector_distance3(joint.Translation, rtm::vector_set(2.0f, 1.6f, 0.0f)) < 1e-5f);
   // The collider's ends are its offsets along the joint's axes: +X of the joint is −Z of the
   // world, turned a quarter turn about Y.
   CHECK(rtm::vector_distance3(debug.colliders[0].start, rtm::vector_set(2.0f, 1.6f, -0.1f)) < 1e-5f);
   CHECK(rtm::vector_distance3(debug.colliders[0].end, rtm::vector_add(joint.Translation, rtm::quat_mul_vector3(rtm::vector_set(0.1f, 0.2f, 0.0f), joint.Rotation))) < 1e-5f);
}


TEST_CASE("Jiggle bones with joints the skeleton does not have move nothing", "[scene][jiggle]") {
   JiggleFixture fixture;
   pk::JiggleBones jiggle = MakeTail(1.0f);
   jiggle.Chains[0].End = "Tail9";
   fixture.Start(jiggle);
   fixture.Run(10);
   CheckAtRest(fixture);
   CHECK(fixture.world.GetJiggle().Inspect(fixture.world.GetScene(), fixture.character).chains.empty());
}


TEST_CASE("Jiggle chains are resolved again when their skeleton is reimported", "[scene][jiggle]") {
   JiggleFixture fixture;
   fixture.Start(MakeTail(1.0f));
   fixture.Run(10);

   SECTION("With its joints in another order") {
      // The head is where the tail started.
      fixture.Reimport(pk::Skeleton({"Root", "Hips", "Head", "Tail1", "Tail2", "Tail3"}, {pk::NoParent, 0, 1, 1, 3, 4}, {Offset(0.0f, 0.0f, 0.0f), Offset(0.0f, 1.0f, 0.0f), Offset(0.0f, 0.6f, 0.0f), Offset(0.0f, 0.0f, -0.1f), Offset(0.0f, 0.0f, -0.15f), Offset(0.0f, 0.0f, -0.15f)}));
      fixture.Run(300);
      CHECK(rtm::vector_distance3(fixture.GetJoint(2), rtm::vector_set(0.0f, 1.6f, 0.0f)) < 1e-5f);
      CHECK(rtm::vector_distance3(fixture.GetJoint(3), rtm::vector_set(0.0f, 1.0f, -0.1f)) < 1e-5f);
      CHECK(rtm::vector_get_y(fixture.GetJoint(5)) < rtm::vector_get_y(fixture.GetJoint(4)));
      CHECK_THAT(rtm::vector_distance3(fixture.GetJoint(5), fixture.GetJoint(4)), WithinAbs(0.15f, 1e-4f));
   }

   SECTION("With fewer joints, the tail's among them") {
      // Four joints, so that the tail's end was past the end of the new pose.
      fixture.Reimport(pk::Skeleton({"Hips", "Tail1", "Tail2", "Tail3"}, {pk::NoParent, 0, 1, 2}, {Offset(0.0f, 1.0f, 0.0f), Offset(0.0f, 0.0f, -0.1f), Offset(0.0f, 0.0f, -0.15f), Offset(0.0f, 0.0f, -0.15f)}));
      fixture.Run(300);
      REQUIRE(fixture.GetPose().size() == 4);
      CHECK(rtm::vector_distance3(fixture.GetJoint(1), rtm::vector_set(0.0f, 1.0f, -0.1f)) < 1e-5f);
      CHECK(rtm::vector_get_y(fixture.GetJoint(3)) < rtm::vector_get_y(fixture.GetJoint(2)));
   }

   SECTION("Without the tail") {
      fixture.Reimport(pk::Skeleton({"Root", "Hips"}, {pk::NoParent, 0}, {Offset(0.0f, 0.0f, 0.0f), Offset(0.0f, 1.0f, 0.0f)}));
      fixture.Run(10);
      REQUIRE(fixture.GetPose().size() == 2);
      CHECK(rtm::vector_distance3(fixture.GetJoint(1), rtm::vector_set(0.0f, 1.0f, 0.0f)) < 1e-5f);
      CHECK(fixture.world.GetJiggle().Inspect(fixture.world.GetScene(), fixture.character).chains.empty());
   }
}
