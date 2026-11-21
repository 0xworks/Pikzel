#pragma once

#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <cstdint>

// A scene with a physics world, and helpers for building simple levels in it out of boxes. Box3D
// steps on the test's thread alone unless the fixture is given worker threads.
struct PhysicsFixture {
   explicit PhysicsFixture(const uint32_t threadCount = 0)
   : jobs({.threadCount = threadCount}) {}

   Pikzel::JobPool jobs;
   Pikzel::Scene scene{uint64_t{1}};
   Pikzel::PhysicsWorld physics{jobs};

   // A static box, of the given half size, centred at position.
   Pikzel::Entity AddBox(const rtm::vector4f position, const rtm::vector4f halfExtents, const rtm::quatf rotation = rtm::quat_identity()) {
      const Pikzel::Entity entity = scene.CreateEntity();
      Pikzel::Transform& transform = scene.Get<Pikzel::Transform>(entity);
      transform.Translation = position;
      transform.Rotation = rotation;
      scene.Add<Pikzel::Collider>(entity, Pikzel::Collider{.HalfExtents = halfExtents});
      return entity;
   }

   // A floor 40 m square, with its top at y = 0.
   Pikzel::Entity AddGround() {
      return AddBox(rtm::vector_set(0.0f, -0.5f, 0.0f), rtm::vector_set(20.0f, 0.5f, 20.0f));
   }

   Pikzel::Entity AddDynamicBox(const rtm::vector4f position, const float halfExtent = 0.5f) {
      const Pikzel::Entity entity = AddBox(position, rtm::vector_set(halfExtent));
      scene.Add<Pikzel::RigidBody>(entity);
      return entity;
   }

   // Runs the physics world for seconds, in frames of frameTime.
   void Simulate(const float seconds, const float frameTime = 1.0f / 60.0f) {
      for (float time = 0.0f; time < seconds; time += frameTime) {
         physics.Update(scene, frameTime);
      }
   }

   rtm::vector4f GetPosition(const Pikzel::Entity entity) const {
      return scene.Get<Pikzel::Transform>(entity).Translation;
   }
};
