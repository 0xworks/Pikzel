#include "Pikzel/Gameplay/PlayerCharacter.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/Transform.h"

#include "GameplayTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float Pi = std::numbers::pi_v<float>;

// A character that moves itself (it has no Animator to move it by root motion), turning and
// changing speed at once, so that each frame's movement is easy to work out.
pk::Entity AddCharacter(pk::Scene& scene) {
   const pk::Entity entity = scene.CreateEntity("Character");
   scene.Add<pk::PlayerCharacter>(entity, pk::PlayerCharacter{.WalkSpeed = 2.0f, .RunSpeed = 5.0f, .Acceleration = 0.0f, .TurnRate = 0.0f});
   return entity;
}


// The way the entity faces: its local +Z in world space.
rtm::vector4f GetFacing(const pk::Scene& scene, const pk::Entity entity) {
   return rtm::quat_mul_vector3(rtm::vector_set(0.0f, 0.0f, 1.0f), scene.Get<pk::Transform>(entity).Rotation);
}


void CheckVector(const rtm::vector4f actual, const float x, const float y, const float z) {
   CHECK_THAT(rtm::vector_get_x(actual), WithinAbs(x, 1e-5f));
   CHECK_THAT(rtm::vector_get_y(actual), WithinAbs(y, 1e-5f));
   CHECK_THAT(rtm::vector_get_z(actual), WithinAbs(z, 1e-5f));
}

}


TEST_CASE("Without a camera, a player character moves forward along -Z", "[gameplay][character]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   const pk::Entity character = AddCharacter(scene);

   fixture.world.Update(WithKeysDown({pk::Key::W}), 0.1f);
   CheckVector(GetFacing(scene, character), 0.0f, 0.0f, -1.0f);
   CheckVector(scene.Get<pk::Transform>(character).Translation, 0.0f, 0.0f, -0.2f);
}


TEST_CASE("A player character moves relative to the active camera, along the ground", "[gameplay][character]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   const pk::Entity character = AddCharacter(scene);

   // A camera turned a quarter turn left, looking along -X, and tilted down: forward along the
   // ground is -X, and right is -Z.
   const pk::Entity camera = scene.CreateEntity("Camera");
   scene.Add<pk::Camera>(camera);
   const rtm::quatf tilt = rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), -0.5f);
   const rtm::quatf turn = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), Pi / 2.0f);
   scene.Get<pk::Transform>(camera).Rotation = rtm::quat_mul(tilt, turn);

   SECTION("Forward") {
      fixture.world.Update(WithKeysDown({pk::Key::W}), 0.1f);
      CheckVector(GetFacing(scene, character), -1.0f, 0.0f, 0.0f);
      CheckVector(scene.Get<pk::Transform>(character).Translation, -0.2f, 0.0f, 0.0f);
   }

   SECTION("Right") {
      fixture.world.Update(WithKeysDown({pk::Key::D}), 0.1f);
      CheckVector(GetFacing(scene, character), 0.0f, 0.0f, -1.0f);
      CheckVector(scene.Get<pk::Transform>(character).Translation, 0.0f, 0.0f, -0.2f);
   }
}


TEST_CASE("A player character turns no faster than its turn rate, the shorter way round", "[gameplay][character]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   const pk::Entity character = AddCharacter(scene);
   scene.Get<pk::PlayerCharacter>(character).TurnRate = 1.0f;

   // Facing +Z, and asked to go right of an unturned camera, +X: a quarter turn to the left,
   // seen from above, which is a positive turn about +Y.
   fixture.world.Update(WithKeysDown({pk::Key::D}), 0.1f);
   const rtm::vector4f facing = GetFacing(scene, character);
   CHECK_THAT(std::atan2(rtm::vector_get_x(facing), rtm::vector_get_z(facing)), WithinAbs(0.1f, 1e-5f));
}


TEST_CASE("A player character speeds up to a walk, or a run while sprinting, and gives its graph the speed", "[gameplay][character]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   const pk::Entity character = AddCharacter(scene);
   scene.Get<pk::PlayerCharacter>(character).Acceleration = 10.0f;
   scene.Add<pk::Animator>(character);

   fixture.world.Update(WithKeysDown({pk::Key::W}), 0.1f);
   CHECK_THAT(scene.Get<pk::PlayerCharacter>(character).Speed, WithinAbs(1.0f, 1e-5f));
   CHECK_THAT(scene.Get<pk::Animator>(character).Inputs.at("Speed"), WithinAbs(1.0f, 1e-5f));

   fixture.world.Update(WithKeysDown({pk::Key::W}), 0.1f);
   CHECK_THAT(scene.Get<pk::PlayerCharacter>(character).Speed, WithinAbs(2.0f, 1e-5f));
   fixture.world.Update(WithKeysDown({pk::Key::W}), 0.1f);
   CHECK_THAT(scene.Get<pk::PlayerCharacter>(character).Speed, WithinAbs(2.0f, 1e-5f));

   fixture.world.Update(WithKeysDown({pk::Key::W, pk::Key::LeftShift}), 0.1f);
   CHECK_THAT(scene.Get<pk::PlayerCharacter>(character).Speed, WithinAbs(3.0f, 1e-5f));

   // Letting go slows it down at the same rate.
   fixture.world.Update({}, 0.1f);
   CHECK_THAT(scene.Get<pk::PlayerCharacter>(character).Speed, WithinAbs(2.0f, 1e-5f));
}


TEST_CASE("A player character fires its jump trigger once per press", "[gameplay][character]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   const pk::Entity character = AddCharacter(scene);
   // Without a graph, nothing reads the triggers, so they stay to be counted.
   scene.Add<pk::Animator>(character);

   fixture.world.Update(WithKeysDown({pk::Key::Space}), 0.1f);
   fixture.world.Update(WithKeysDown({pk::Key::Space}), 0.1f);
   CHECK(std::ranges::count(scene.Get<pk::Animator>(character).Triggers, "Jump") == 1);
}


TEST_CASE("A player character driven by root motion is turned but not moved", "[gameplay][character]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   const pk::Entity character = AddCharacter(scene);
   scene.Add<pk::Animator>(character);

   fixture.world.Update(WithKeysDown({pk::Key::W}), 0.1f);
   CheckVector(GetFacing(scene, character), 0.0f, 0.0f, -1.0f);
   CheckVector(scene.Get<pk::Transform>(character).Translation, 0.0f, 0.0f, 0.0f);
   CHECK_THAT(scene.Get<pk::Animator>(character).Inputs.at("Speed"), WithinAbs(2.0f, 1e-5f));
}


TEST_CASE("A player character whose Animator does not apply root motion moves itself", "[gameplay][character]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   const pk::Entity character = AddCharacter(scene);
   scene.Add<pk::Animator>(character, pk::Animator{.IsRootMotionApplied = false});

   fixture.world.Update(WithKeysDown({pk::Key::W}), 0.1f);
   CheckVector(scene.Get<pk::Transform>(character).Translation, 0.0f, 0.0f, -0.2f);
   CHECK_THAT(scene.Get<pk::Animator>(character).Inputs.at("Speed"), WithinAbs(2.0f, 1e-5f));
}


TEST_CASE("A previewed scene's player characters do not move", "[gameplay][character]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   const pk::Entity character = AddCharacter(scene);
   fixture.world.SetSimulating(false);

   fixture.world.Update(WithKeysDown({pk::Key::W}), 0.1f);
   CheckVector(GetFacing(scene, character), 0.0f, 0.0f, 1.0f);
   CheckVector(scene.Get<pk::Transform>(character).Translation, 0.0f, 0.0f, 0.0f);
}


namespace {

// A floor with its top at y = 0, and a wall whose face is at z = -2, in front of a character
// that walks forward along -Z.
void AddFloorAndWall(pk::Scene& scene) {
   const pk::Entity floor = scene.CreateEntity("Floor");
   scene.Get<pk::Transform>(floor).Translation = rtm::vector_set(0.0f, -0.5f, 0.0f);
   scene.Add<pk::Collider>(floor, pk::Collider{.HalfExtents = rtm::vector_set(20.0f, 0.5f, 20.0f)});
   const pk::Entity wall = scene.CreateEntity("Wall");
   scene.Get<pk::Transform>(wall).Translation = rtm::vector_set(0.0f, 1.5f, -2.5f);
   scene.Add<pk::Collider>(wall, pk::Collider{.HalfExtents = rtm::vector_set(5.0f, 1.5f, 0.5f)});
}

}


TEST_CASE("A player character with a controller is stopped by walls", "[gameplay][character][physics]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   AddFloorAndWall(scene);
   const pk::Entity character = AddCharacter(scene);
   scene.Add<pk::CharacterController>(character);

   for (int frame = 0; frame < 120; ++frame) {
      fixture.world.Update(WithKeysDown({pk::Key::W}), 1.0f / 60.0f);
   }
   // Walking at 2 m/s for two seconds would take it to z = -4; the wall stops its capsule's side
   // at its face.
   CHECK_THAT(rtm::vector_get_z(scene.Get<pk::Transform>(character).Translation), WithinAbs(-2.0f + 0.3f, 0.02f));
}


TEST_CASE("A player character with a controller jumps from the ground", "[gameplay][character][physics]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   AddFloorAndWall(scene);
   const pk::Entity character = AddCharacter(scene);
   scene.Add<pk::CharacterController>(character);
   for (int frame = 0; frame < 30; ++frame) {
      fixture.world.Update({}, 1.0f / 60.0f);
   }
   REQUIRE(scene.Get<pk::CharacterController>(character).IsGrounded);

   fixture.world.Update(WithKeysDown({pk::Key::Space}), 1.0f / 60.0f);
   float highest = 0.0f;
   for (int frame = 0; frame < 30; ++frame) {
      // Holding the key does not jump again in the air.
      fixture.world.Update(WithKeysDown({pk::Key::Space}), 1.0f / 60.0f);
      const float height = rtm::vector_get_y(scene.Get<pk::Transform>(character).Translation);
      highest = std::max(highest, height);
   }
   CHECK(highest > 0.9f);
   CHECK(highest < 1.1f);
}


TEST_CASE("A player character can give its graph the speed physics measured", "[gameplay][character][physics]") {
   const pk::CharacterMovement movement = GENERATE(pk::CharacterMovement::Kinematic, pk::CharacterMovement::Dynamic);
   CAPTURE(movement == pk::CharacterMovement::Dynamic ? "Dynamic" : "Kinematic");
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   AddFloorAndWall(scene);
   const pk::Entity character = AddCharacter(scene);
   scene.Get<pk::PlayerCharacter>(character).SpeedInputSource = pk::SpeedSource::Measured;
   scene.Add<pk::Animator>(character, pk::Animator{.IsRootMotionApplied = false});
   scene.Add<pk::CharacterController>(character, pk::CharacterController{.Movement = movement});
   const auto speedInput = [&] {
      return scene.Get<pk::Animator>(character).Inputs.at("Speed");
   };
   for (int frame = 0; frame < 30; ++frame) {
      fixture.world.Update({}, 1.0f / 60.0f);
   }

   // On open ground, it goes as fast as it was asked to.
   for (int frame = 0; frame < 30; ++frame) {
      fixture.world.Update(WithKeysDown({pk::Key::W}), 1.0f / 60.0f);
   }
   CHECK_THAT(speedInput(), WithinAbs(2.0f, 0.1f));

   // Against the wall, it is still asked to walk, but is not going anywhere.
   for (int frame = 0; frame < 90; ++frame) {
      fixture.world.Update(WithKeysDown({pk::Key::W}), 1.0f / 60.0f);
   }
   CHECK_THAT(scene.Get<pk::PlayerCharacter>(character).Speed, WithinAbs(2.0f, 1e-5f));
   CHECK_THAT(speedInput(), WithinAbs(0.0f, 0.1f));
}
