#include "Pikzel/Gameplay/PlayerCharacter.h"
#include "Pikzel/Gameplay/ThirdPersonCamera.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/Components/Transform.h"

#include "GameplayTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <cmath>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

struct Rig {
   pk::Entity target;
   pk::Entity camera;
};


// A target at the origin, and a camera orbiting it from where it is placed, Distance 4 from a
// pivot 1.5 above the target.
Rig
AddRig(pk::Scene& scene, const rtm::vector4f cameraPosition) {
   const pk::Entity target = scene.CreateEntity("Target");
   const pk::Entity camera = scene.CreateEntity("Camera");
   scene.Add<pk::Camera>(camera);
   scene.Add<pk::ThirdPersonCamera>(camera, pk::ThirdPersonCamera{.Target = scene.Get<const pk::Id>(target), .Distance = 4.0f, .Height = 1.5f});
   scene.Get<pk::Transform>(camera).Translation = cameraPosition;
   return {.target = target, .camera = camera};
}


void
CheckVector(const rtm::vector4f actual, const float x, const float y, const float z) {
   CHECK_THAT(rtm::vector_get_x(actual), WithinAbs(x, 1e-4f));
   CHECK_THAT(rtm::vector_get_y(actual), WithinAbs(y, 1e-4f));
   CHECK_THAT(rtm::vector_get_z(actual), WithinAbs(z, 1e-4f));
}


rtm::vector4f
GetPosition(const pk::Scene& scene, const pk::Entity entity) {
   return scene.Get<pk::Transform>(entity).Translation;
}


// The way the camera looks: its -Z.
rtm::vector4f
GetView(const pk::Scene& scene, const pk::Entity entity) {
   return rtm::quat_mul_vector3(rtm::vector_set(0.0f, 0.0f, -1.0f), scene.Get<pk::Transform>(entity).Rotation);
}

}


TEST_CASE("A third person camera starts in the direction it was placed, at its distance, looking at the pivot", "[gameplay][camera]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   // Behind and above the pivot (0, 1.5, 0), at 3 up and 4 back: 5 away, along (0, 0.6, 0.8).
   const Rig rig = AddRig(scene, rtm::vector_set(0.0f, 4.5f, 4.0f));

   fixture.world.Update({}, 0.1f);
   CheckVector(GetPosition(scene, rig.camera), 0.0f, 1.5f + 4.0f * 0.6f, 4.0f * 0.8f);
   CheckVector(GetView(scene, rig.camera), 0.0f, -0.6f, -0.8f);
   CHECK_THAT(scene.Get<pk::ThirdPersonCamera>(rig.camera).Pitch, WithinAbs(std::asin(0.6f), 1e-5f));
}


TEST_CASE("A third person camera follows its target", "[gameplay][camera]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   const Rig rig = AddRig(scene, rtm::vector_set(0.0f, 1.5f, 4.0f));
   fixture.world.Update({}, 0.1f);

   scene.Get<pk::Transform>(rig.target).Translation = rtm::vector_set(2.0f, 0.0f, -1.0f);
   fixture.world.Update({}, 0.1f);
   CheckVector(GetPosition(scene, rig.camera), 2.0f, 1.5f, 3.0f);
}


TEST_CASE("Looking right orbits a third person camera so that its view turns right", "[gameplay][camera]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   const Rig rig = AddRig(scene, rtm::vector_set(0.0f, 1.5f, 4.0f));
   fixture.world.Update(WithCursorAt(0.0, 0.0), 0.1f);

   // 100 units right turns the view by 0.25 radians, clockwise seen from above: the camera moves
   // to the pivot's left (-X), and looks to the right of -Z (+X).
   fixture.world.Update(WithCursorAt(100.0, 0.0), 0.1f);
   const float angle = 100.0f * GameplayFixture::LookScale;
   CHECK_THAT(scene.Get<pk::ThirdPersonCamera>(rig.camera).Yaw, WithinAbs(-angle, 1e-5f));
   CheckVector(GetPosition(scene, rig.camera), -4.0f * std::sin(angle), 1.5f, 4.0f * std::cos(angle));
   CheckVector(GetView(scene, rig.camera), std::sin(angle), 0.0f, -std::cos(angle));
}


TEST_CASE("Looking up lowers a third person camera, no further than its lowest pitch", "[gameplay][camera]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   const Rig rig = AddRig(scene, rtm::vector_set(0.0f, 1.5f, 4.0f));
   fixture.world.Update(WithCursorAt(0.0, 0.0), 0.1f);

   // Up the screen is -Y in cursor coordinates.
   fixture.world.Update(WithCursorAt(0.0, -40.0), 0.1f);
   CHECK_THAT(scene.Get<pk::ThirdPersonCamera>(rig.camera).Pitch, WithinAbs(-40.0f * GameplayFixture::LookScale, 1e-5f));

   fixture.world.Update(WithCursorAt(0.0, -10000.0), 0.1f);
   const float minPitch = scene.Get<pk::ThirdPersonCamera>(rig.camera).MinPitch;
   CHECK(scene.Get<pk::ThirdPersonCamera>(rig.camera).Pitch == minPitch);
   CheckVector(GetPosition(scene, rig.camera), 0.0f, 1.5f + 4.0f * std::sin(minPitch), 4.0f * std::cos(minPitch));
}


TEST_CASE("A third person camera without a target stays where it is", "[gameplay][camera]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   const Rig rig = AddRig(scene, rtm::vector_set(1.0f, 2.0f, 3.0f));
   scene.DestroyEntity(rig.target);

   fixture.world.Update({}, 0.1f);
   CheckVector(GetPosition(scene, rig.camera), 1.0f, 2.0f, 3.0f);
}


TEST_CASE("A child camera is placed in world space, whatever its parent", "[gameplay][camera]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   const Rig rig = AddRig(scene, rtm::vector_set(0.0f, 1.5f, 4.0f));
   // Parented to the target, which then moves and turns: the camera keeps its own orbit.
   scene.SetParent(rig.camera, rig.target);
   fixture.world.Update({}, 0.1f);

   pk::Transform& target = scene.Get<pk::Transform>(rig.target);
   target.Translation = rtm::vector_set(3.0f, 0.0f, 0.0f);
   target.Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 1.0f);
   fixture.world.Update({}, 0.1f);
   CheckVector(scene.ComputeWorldTransform(rig.camera).Translation, 3.0f, 1.5f, 4.0f);
}


TEST_CASE("Pushing forward walks a player character away from its third person camera", "[gameplay][camera][character]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   // The camera to the character's right (+X), looking towards -X.
   const Rig rig = AddRig(scene, rtm::vector_set(4.0f, 1.5f, 0.0f));
   scene.Add<pk::PlayerCharacter>(rig.target, pk::PlayerCharacter{.WalkSpeed = 2.0f, .Acceleration = 0.0f, .TurnRate = 0.0f});
   // The first frame places the camera; the character steers by where it is from then on.
   fixture.world.Update({}, 0.1f);

   fixture.world.Update(WithKeysDown({pk::Key::W}), 0.1f);
   CheckVector(GetPosition(scene, rig.target), -0.2f, 0.0f, 0.0f);
   // And the camera has followed it, in the same frame.
   CheckVector(GetPosition(scene, rig.camera), 3.8f, 1.5f, 0.0f);
}


namespace {

// A wall across the camera's way back from the pivot: its near face at z = 2.25.
pk::Entity
AddWall(pk::Scene& scene) {
   const pk::Entity wall = scene.CreateEntity("Wall");
   scene.Get<pk::Transform>(wall).Translation = rtm::vector_set(0.0f, 1.5f, 2.5f);
   scene.Add<pk::Collider>(wall, pk::Collider{.HalfExtents = rtm::vector_set(5.0f, 3.0f, 0.25f)});
   return wall;
}

}


TEST_CASE("A third person camera's spring arm pulls it in front of a wall, and eases back out", "[gameplay][camera][physics]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   const Rig rig = AddRig(scene, rtm::vector_set(0.0f, 1.5f, 4.0f));
   const pk::Entity wall = AddWall(scene);

   // The sphere, 0.2 in radius, touches the wall's face at 2.25 when its centre is 2.05 out, or
   // a few millimetres short of that: the physics engine keeps a skin round its shapes.
   fixture.world.Update({}, 0.1f);
   const float pulledIn = rtm::vector_get_z(GetPosition(scene, rig.camera));
   CHECK_THAT(pulledIn, WithinAbs(2.05f, 0.01f));
   CheckVector(GetPosition(scene, rig.camera), 0.0f, 1.5f, pulledIn);

   // With the wall gone, the arm eases out: in 0.1 s, at a return time of 0.25 s, it closes
   // 1 - e^(-0.4) of its gap.
   scene.DestroyEntity(wall);
   fixture.world.Update({}, 0.1f);
   CheckVector(GetPosition(scene, rig.camera), 0.0f, 1.5f, pulledIn + (4.0f - pulledIn) * (1.0f - std::exp(-0.1f / 0.25f)));
   for (int frame = 0; frame < 100; ++frame) {
      fixture.world.Update({}, 0.1f);
   }
   CheckVector(GetPosition(scene, rig.camera), 0.0f, 1.5f, 4.0f);
}


TEST_CASE("A third person camera without a probe passes through walls", "[gameplay][camera][physics]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   const Rig rig = AddRig(scene, rtm::vector_set(0.0f, 1.5f, 4.0f));
   scene.Get<pk::ThirdPersonCamera>(rig.camera).ProbeRadius = 0.0f;
   AddWall(scene);

   fixture.world.Update({}, 0.1f);
   CheckVector(GetPosition(scene, rig.camera), 0.0f, 1.5f, 4.0f);
}


TEST_CASE("A third person camera's spring arm passes through its target", "[gameplay][camera][physics]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   const Rig rig = AddRig(scene, rtm::vector_set(0.0f, 1.5f, 4.0f));
   // A body round the pivot, as a character's is.
   scene.Add<pk::Collider>(rig.target, pk::Collider{.Center = rtm::vector_set(0.0f, 1.0f, 0.0f), .Shape = pk::ColliderShape::Capsule, .Radius = 0.4f, .Height = 2.0f});

   fixture.world.Update({}, 0.1f);
   CheckVector(GetPosition(scene, rig.camera), 0.0f, 1.5f, 4.0f);
}


TEST_CASE("A third person camera's pivot trails its target by its follow times", "[gameplay][camera]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   const Rig rig = AddRig(scene, rtm::vector_set(0.0f, 1.5f, 4.0f));
   pk::ThirdPersonCamera& orbit = scene.Get<pk::ThirdPersonCamera>(rig.camera);
   orbit.VerticalFollowTime = 0.2f;
   // The first frame starts the pivot on the target.
   fixture.world.Update({}, 0.1f);
   CheckVector(GetPosition(scene, rig.camera), 0.0f, 1.5f, 4.0f);

   // A step up and across: across, the pivot follows exactly; up, it closes 1 - e^(-0.1 / 0.2)
   // of the metre.
   scene.Get<pk::Transform>(rig.target).Translation = rtm::vector_set(1.0f, 1.0f, 0.0f);
   fixture.world.Update({}, 0.1f);
   CheckVector(rtm::vector_load3(&orbit.Pivot), 1.0f, 1.5f + (1.0f - std::exp(-0.5f)), 0.0f);
}


TEST_CASE("A third person camera's pivot trails by the same time at any frame rate", "[gameplay][camera]") {
   const auto pivotAfter = [](const int frames) {
      GameplayFixture fixture;
      pk::Scene& scene = fixture.world.GetScene();
      const Rig rig = AddRig(scene, rtm::vector_set(0.0f, 1.5f, 4.0f));
      scene.Get<pk::ThirdPersonCamera>(rig.camera).FollowTime = 0.3f;
      fixture.world.Update({}, 0.1f);
      scene.Get<pk::Transform>(rig.target).Translation = rtm::vector_set(2.0f, 0.0f, 0.0f);
      // Frames are at most 0.1 s long (see World::Update).
      for (int frame = 0; frame < frames; ++frame) {
         fixture.world.Update({}, 0.1f / static_cast<float>(frames));
      }
      return scene.Get<pk::ThirdPersonCamera>(rig.camera).Pivot.x;
   };
   CHECK_THAT(pivotAfter(1), WithinAbs(2.0f * (1.0f - std::exp(-0.1f / 0.3f)), 1e-4f));
   CHECK_THAT(pivotAfter(4), WithinAbs(pivotAfter(1), 1e-4f));
}
