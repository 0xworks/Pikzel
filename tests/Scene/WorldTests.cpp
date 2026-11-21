#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/GameplaySystem.h"
#include "Pikzel/Scene/World.h"

#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/matrix3x4f.h>
#include <rtm/vector4f.h>

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

// A world with nothing to load: scenes without models need no compiled assets.
struct WorldFixture {
   TemporaryDirectory directory{"WorldTests"};
   pk::JobPool backgroundJobs{{.name = "Background worker", .threadCount = 2}};
   pk::AssetManager assets{{.directory = directory.GetPath()}, backgroundJobs};
   pk::JobPool jobs;
   pk::World world{assets, jobs, {{.name = "Jump", .bindings = {{.source = pk::Key::Space}}}}};
};


pk::InputFrame WithKeyDown(const pk::Key key) {
   pk::InputFrame frame;
   frame.keysDown[static_cast<size_t>(key)] = true;
   return frame;
}


// Writes down each call it gets, with its name, into a log the test keeps.
class RecordingSystem : public pk::GameplaySystem {
public:
   RecordingSystem(std::string name, std::vector<std::string>& log)
   : m_Name(std::move(name))
   , m_Log(log) {}

   void Update(pk::GameplayContext& context) override {
      m_Log.push_back(m_Name + ".Update");
      m_DeltaTime = context.deltaTime;
   }

   void LateUpdate(pk::GameplayContext&) override {
      m_Log.push_back(m_Name + ".LateUpdate");
   }

   void Reset() override {
      m_Log.push_back(m_Name + ".Reset");
   }

   float GetDeltaTime() const {
      return m_DeltaTime;
   }

private:
   std::string m_Name;
   std::vector<std::string>& m_Log;
   float m_DeltaTime = 0.0f;
};


// Moves an entity in Update, and records in LateUpdate where its world transform was then.
class MovingSystem : public pk::GameplaySystem {
public:
   explicit MovingSystem(const pk::Entity entity)
   : m_Entity(entity) {}

   void Update(pk::GameplayContext& context) override {
      context.scene.Get<pk::Transform>(m_Entity).Translation = rtm::vector_set(5.0f, 0.0f, 0.0f);
   }

   void LateUpdate(pk::GameplayContext& context) override {
      m_LateWorldX = rtm::vector_get_x(context.scene.Get<const pk::WorldTransform>(m_Entity).Matrix.w_axis);
   }

   float GetLateWorldX() const {
      return m_LateWorldX;
   }

private:
   pk::Entity m_Entity;
   float m_LateWorldX = -1.0f;
};

}


TEST_CASE("The clock is limited to MaxDeltaTime", "[scene][world]") {
   WorldFixture fixture;
   pk::World& world = fixture.world;

   world.Update({}, 0.02f);
   CHECK(world.GetDeltaTime() == 0.02f);

   world.Update({}, 5.0f);
   CHECK(world.GetDeltaTime() == pk::World::MaxDeltaTime);

   world.Update({}, -1.0f);
   CHECK(world.GetDeltaTime() == 0.0f);
}


TEST_CASE("A paused world stands still, and steps one frame at a time", "[scene][world]") {
   WorldFixture fixture;
   pk::World& world = fixture.world;

   world.SetPaused(true);
   world.Update({}, 0.02f);
   CHECK(world.GetDeltaTime() == 0.0f);

   world.Step();
   world.Update({}, 0.02f);
   CHECK(world.GetDeltaTime() == pk::World::StepDeltaTime);
   world.Update({}, 0.02f);
   CHECK(world.GetDeltaTime() == 0.0f);

   // Stepping a world that is not paused does nothing: it is advancing anyway.
   world.SetPaused(false);
   world.Step();
   world.Update({}, 0.02f);
   CHECK(world.GetDeltaTime() == 0.02f);
}


TEST_CASE("Input flows into the input state and actions every frame, paused or not", "[scene][world]") {
   WorldFixture fixture;
   pk::World& world = fixture.world;
   world.SetPaused(true);

   world.Update(WithKeyDown(pk::Key::Space), 0.02f);
   CHECK(world.GetInput().IsKeyPressed(pk::Key::Space));
   CHECK(world.GetInputMap().IsPressed("Jump"));

   world.Update(WithKeyDown(pk::Key::Space), 0.02f);
   CHECK(world.GetInputMap().IsDown("Jump"));
   CHECK_FALSE(world.GetInputMap().IsPressed("Jump"));
}


TEST_CASE("Input resumed after a gap does not report keys already held as pressed", "[scene][world]") {
   WorldFixture fixture;
   pk::World& world = fixture.world;
   world.Update({}, 0.02f);

   world.ResumeInput();
   world.Update(WithKeyDown(pk::Key::Space), 0.02f);
   CHECK(world.GetInputMap().IsDown("Jump"));
   CHECK_FALSE(world.GetInputMap().IsPressed("Jump"));

   // Only the frame after ResumeInput resumes: the next compares as usual.
   world.Update({}, 0.02f);
   CHECK(world.GetInputMap().IsReleased("Jump"));
}


TEST_CASE("Update works out world transforms, so a moved entity is drawn where it is", "[scene][world]") {
   WorldFixture fixture;
   pk::World& world = fixture.world;
   pk::Scene& scene = world.GetScene();
   const pk::Entity parent = scene.CreateEntity("Parent");
   const pk::Entity child = scene.CreateEntity("Child");
   scene.SetParent(child, parent);
   scene.Get<pk::Transform>(parent).Translation = rtm::vector_set(1.0f, 2.0f, 3.0f);
   scene.Get<pk::Transform>(child).Translation = rtm::vector_set(0.0f, 1.0f, 0.0f);

   world.Update({}, 0.02f);
   const rtm::vector4f position = scene.Get<const pk::WorldTransform>(child).Matrix.w_axis;
   CHECK_THAT(rtm::vector_get_x(position), WithinAbs(1.0f, 1e-6f));
   CHECK_THAT(rtm::vector_get_y(position), WithinAbs(3.0f, 1e-6f));
   CHECK_THAT(rtm::vector_get_z(position), WithinAbs(3.0f, 1e-6f));
}


TEST_CASE("Stopping the simulation clears the runtime state", "[scene][world]") {
   WorldFixture fixture;
   pk::World& world = fixture.world;
   CHECK(world.IsSimulating());

   const pk::Entity camera = world.GetScene().CreateEntity("Camera");
   world.GetScene().Add<pk::Camera>(camera);
   world.GetCameras().Push(camera);
   world.SetPaused(true);

   world.SetSimulating(false);
   CHECK_FALSE(world.IsSimulating());
   CHECK_FALSE(world.IsPaused());
   CHECK(world.GetCameras().GetStack().empty());
}


TEST_CASE("Setting a scene replaces the old one in the same Scene object, ready to draw", "[scene][world]") {
   WorldFixture fixture;
   pk::World& world = fixture.world;
   const pk::Scene* const sceneObject = &world.GetScene();
   world.GetScene().CreateEntity("Old");
   world.SetPaused(true);

   pk::Scene scene;
   const pk::Entity entity = scene.CreateEntity("New");
   scene.Get<pk::Transform>(entity).Translation = rtm::vector_set(4.0f, 0.0f, 0.0f);
   world.SetScene(std::move(scene));

   CHECK(&world.GetScene() == sceneObject);
   CHECK(world.GetScene().GetEntityCount() == 1);
   CHECK_FALSE(world.IsPaused());
   CHECK_THAT(rtm::vector_get_x(world.GetScene().Get<const pk::WorldTransform>(entity).Matrix.w_axis), WithinAbs(4.0f, 1e-6f));
}


TEST_CASE("Gameplay systems run in the order added: every Update, then every LateUpdate", "[scene][world][gameplay]") {
   WorldFixture fixture;
   pk::World& world = fixture.world;
   std::vector<std::string> log;
   auto first = std::make_unique<RecordingSystem>("A", log);
   const RecordingSystem* firstSystem = first.get();
   world.AddGameplaySystem(std::move(first));
   world.AddGameplaySystem(std::make_unique<RecordingSystem>("B", log));

   world.Update({}, 0.02f);
   CHECK(log == std::vector<std::string>{"A.Update", "B.Update", "A.LateUpdate", "B.LateUpdate"});
   CHECK(firstSystem->GetDeltaTime() == 0.02f);
}


TEST_CASE("Gameplay runs only while the world simulates and advances", "[scene][world][gameplay]") {
   WorldFixture fixture;
   pk::World& world = fixture.world;
   std::vector<std::string> log;
   world.AddGameplaySystem(std::make_unique<RecordingSystem>("A", log));

   SECTION("Previewing runs no gameplay") {
      world.SetSimulating(false);
      log.clear();
      world.Update({}, 0.02f);
      CHECK(log.empty());
   }

   SECTION("Paused, gameplay runs only for a step") {
      world.SetPaused(true);
      world.Update({}, 0.02f);
      CHECK(log.empty());

      world.Step();
      world.Update({}, 0.02f);
      CHECK(log == std::vector<std::string>{"A.Update", "A.LateUpdate"});
   }
}


TEST_CASE("What gameplay moves shows in the same frame, but late gameplay runs before transforms are worked out", "[scene][world][gameplay]") {
   WorldFixture fixture;
   pk::World& world = fixture.world;
   const pk::Entity entity = world.GetScene().CreateEntity("Moved");
   auto system = std::make_unique<MovingSystem>(entity);
   const MovingSystem* movingSystem = system.get();
   world.AddGameplaySystem(std::move(system));

   world.Update({}, 0.02f);
   CHECK(movingSystem->GetLateWorldX() == 0.0f);
   CHECK(rtm::vector_get_x(world.GetScene().Get<const pk::WorldTransform>(entity).Matrix.w_axis) == 5.0f);
}


TEST_CASE("Gameplay systems are reset when the simulation stops or the scene is replaced", "[scene][world][gameplay]") {
   WorldFixture fixture;
   pk::World& world = fixture.world;
   std::vector<std::string> log;
   world.AddGameplaySystem(std::make_unique<RecordingSystem>("A", log));

   world.SetSimulating(false);
   CHECK(log == std::vector<std::string>{"A.Reset"});

   log.clear();
   world.SetScene(pk::Scene{});
   CHECK(log == std::vector<std::string>{"A.Reset"});
}
