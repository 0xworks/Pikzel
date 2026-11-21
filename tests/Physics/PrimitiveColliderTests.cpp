#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/PrimitiveInstantiation.h"

#include "PhysicsTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/vector4f.h>

#include <optional>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

const rtm::vector4f s_Down = rtm::vector_set(0.0f, -1.0f, 0.0f);

// The height of whatever a ray cast straight down at (x, z) hits first, or nothing.
std::optional<float>
HeightAt(const PhysicsFixture& fixture, const float x, const float z) {
   const std::optional<pk::PhysicsHit> hit = fixture.physics.CastRay(rtm::vector_set(x, 10.0f, z), s_Down, 20.0f);
   if (!hit) {
      return std::nullopt;
   }
   return rtm::vector_get_y(hit->point);
}

}


TEST_CASE("A primitive has its mesh and a collider of its shape", "[physics][primitive]") {
   PhysicsFixture fixture;
   const pk::Entity torus = pk::InstantiatePrimitive(fixture.scene, pk::PrimitiveShape::Torus);

   CHECK(fixture.scene.Get<pk::MeshInstance>(torus).Mesh == pk::GetPrimitiveMeshId(pk::PrimitiveShape::Torus));
   CHECK(fixture.scene.Get<pk::Collider>(torus).Shape == pk::ColliderShape::Torus);
   CHECK_FALSE(fixture.scene.Has<pk::RigidBody>(torus));
}


TEST_CASE("Primitive colliders match the tops of their meshes", "[physics][primitive]") {
   using Size = pk::PrimitiveDimensions;
   PhysicsFixture fixture;

   SECTION("Box") {
      pk::InstantiatePrimitive(fixture.scene, pk::PrimitiveShape::Box);
      fixture.physics.Update(fixture.scene, 0.0f);
      CHECK_THAT(HeightAt(fixture, 0.4f, 0.4f).value_or(-1.0f), WithinAbs(0.5f, 1e-3f));
      CHECK_FALSE(HeightAt(fixture, 0.6f, 0.0f));
   }
   SECTION("Sphere") {
      pk::InstantiatePrimitive(fixture.scene, pk::PrimitiveShape::Sphere);
      fixture.physics.Update(fixture.scene, 0.0f);
      CHECK_THAT(HeightAt(fixture, 0.0f, 0.0f).value_or(-1.0f), WithinAbs(Size::Radius, 1e-3f));
   }
   SECTION("Capsule") {
      pk::InstantiatePrimitive(fixture.scene, pk::PrimitiveShape::Capsule);
      fixture.physics.Update(fixture.scene, 0.0f);
      CHECK_THAT(HeightAt(fixture, 0.0f, 0.0f).value_or(-1.0f), WithinAbs(0.5f * Size::CapsuleHeight, 1e-3f));
   }
   SECTION("Cylinder, flat-topped out to its rim") {
      pk::InstantiatePrimitive(fixture.scene, pk::PrimitiveShape::Cylinder);
      fixture.physics.Update(fixture.scene, 0.0f);
      CHECK_THAT(HeightAt(fixture, 0.0f, 0.0f).value_or(-1.0f), WithinAbs(0.5f * Size::CylinderHeight, 1e-3f));
      CHECK_THAT(HeightAt(fixture, 0.45f, 0.0f).value_or(-1.0f), WithinAbs(0.5f * Size::CylinderHeight, 1e-3f));
      CHECK_FALSE(HeightAt(fixture, 0.55f, 0.0f));
   }
   SECTION("Cone, sloping from its tip") {
      pk::InstantiatePrimitive(fixture.scene, pk::PrimitiveShape::Cone);
      fixture.physics.Update(fixture.scene, 0.0f);
      // Along +X, where the hull has a corner of its base, the slope is exact: halfway out, the
      // surface is halfway down.
      CHECK_THAT(HeightAt(fixture, 0.5f * Size::Radius, 0.0f).value_or(-1.0f), WithinAbs(0.0f, 1e-3f));
   }
   SECTION("Torus, with a hole in the middle") {
      pk::InstantiatePrimitive(fixture.scene, pk::PrimitiveShape::Torus);
      fixture.physics.Update(fixture.scene, 0.0f);
      CHECK_THAT(HeightAt(fixture, Size::TorusRadius, 0.0f).value_or(-1.0f), WithinAbs(Size::TorusTubeRadius, 1e-3f));
      CHECK_FALSE(HeightAt(fixture, 0.0f, 0.0f));
   }
   SECTION("Ramp, rising towards its back") {
      pk::InstantiatePrimitive(fixture.scene, pk::PrimitiveShape::Ramp);
      fixture.physics.Update(fixture.scene, 0.0f);
      CHECK_THAT(HeightAt(fixture, 0.0f, 0.0f).value_or(-1.0f), WithinAbs(0.0f, 1e-3f));
      CHECK_THAT(HeightAt(fixture, 0.3f, -0.4f).value_or(-1.0f), WithinAbs(0.4f, 1e-3f));
      CHECK_THAT(HeightAt(fixture, -0.3f, 0.4f).value_or(-1.0f), WithinAbs(-0.4f, 1e-3f));
   }
   SECTION("Plane, with its top where the plane is") {
      pk::InstantiatePrimitive(fixture.scene, pk::PrimitiveShape::Plane);
      fixture.physics.Update(fixture.scene, 0.0f);
      CHECK_THAT(HeightAt(fixture, 4.0f, -4.0f).value_or(-1.0f), WithinAbs(0.0f, 1e-3f));
   }
}


TEST_CASE("A cylinder's collider scales along each axis", "[physics][primitive]") {
   PhysicsFixture fixture;
   const pk::Entity cylinder = pk::InstantiatePrimitive(fixture.scene, pk::PrimitiveShape::Cylinder);
   fixture.scene.Get<pk::Transform>(cylinder).Scale = rtm::vector_set(3.0f, 2.0f, 1.0f);
   fixture.physics.Update(fixture.scene, 0.0f);

   CHECK_THAT(HeightAt(fixture, 1.4f, 0.0f).value_or(-1.0f), WithinAbs(1.0f, 1e-3f));
   CHECK_FALSE(HeightAt(fixture, 0.0f, 0.6f));
}


TEST_CASE("A ramp mirrored along Z faces the other way", "[physics][primitive]") {
   PhysicsFixture fixture;
   const pk::Entity ramp = pk::InstantiatePrimitive(fixture.scene, pk::PrimitiveShape::Ramp);
   fixture.scene.Get<pk::Transform>(ramp).Scale = rtm::vector_set(1.0f, 1.0f, -1.0f);
   fixture.physics.Update(fixture.scene, 0.0f);

   CHECK_THAT(HeightAt(fixture, 0.0f, 0.4f).value_or(-1.0f), WithinAbs(0.4f, 1e-3f));
}


TEST_CASE("Dynamic primitives fall and come to rest on a plane", "[physics][primitive]") {
   PhysicsFixture fixture;
   pk::InstantiatePrimitive(fixture.scene, pk::PrimitiveShape::Plane);

   SECTION("A cylinder stands on its end") {
      const pk::Entity cylinder = pk::InstantiatePrimitive(fixture.scene, pk::PrimitiveShape::Cylinder);
      fixture.scene.Get<pk::Transform>(cylinder).Translation = rtm::vector_set(0.0f, 2.0f, 0.0f);
      fixture.scene.Add<pk::RigidBody>(cylinder);
      fixture.Simulate(3.0f);
      CHECK_THAT(rtm::vector_get_y(fixture.GetPosition(cylinder)), WithinAbs(0.5f * pk::PrimitiveDimensions::CylinderHeight, 0.02f));
   }
   SECTION("A torus lies flat") {
      const pk::Entity torus = pk::InstantiatePrimitive(fixture.scene, pk::PrimitiveShape::Torus);
      fixture.scene.Get<pk::Transform>(torus).Translation = rtm::vector_set(0.0f, 2.0f, 0.0f);
      fixture.scene.Add<pk::RigidBody>(torus);
      fixture.Simulate(3.0f);
      CHECK_THAT(rtm::vector_get_y(fixture.GetPosition(torus)), WithinAbs(pk::PrimitiveDimensions::TorusTubeRadius, 0.02f));
      CHECK_THAT(rtm::vector_length3(fixture.physics.GetLinearVelocity(torus)), WithinAbs(0.0f, 0.01f));
   }
}
