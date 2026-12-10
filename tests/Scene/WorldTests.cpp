#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/GameplaySystem.h"
#include "Pikzel/Scene/World.h"

#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/matrix3x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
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


pk::InputFrame
WithKeyDown(const pk::Key key) {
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


namespace {

// Records the clock gameplay was given in its last Update, and sets the time scale there, or asks
// for the game to end, if asked to.
class ClockSystem : public pk::GameplaySystem {
public:
   void Update(pk::GameplayContext& context) override {
      ++updateCount;
      deltaTime = context.deltaTime;
      unscaledDeltaTime = context.unscaledDeltaTime;
      fixedDeltaTime = context.fixedDeltaTime;
      fixedStepCount = context.fixedStepCount;
      fixedStepFraction = context.fixedStepFraction;
      totalFixedSteps += context.fixedStepCount;
      if (timeScaleToSet >= 0.0f) {
         context.timeScale = timeScaleToSet;
         timeScaleToSet = -1.0f;
      }
      if (isQuitToRequest) {
         context.isQuitRequested = true;
         isQuitToRequest = false;
      }
   }

   int updateCount = 0;
   float deltaTime = -1.0f;
   float unscaledDeltaTime = -1.0f;
   float fixedDeltaTime = -1.0f;
   int32_t fixedStepCount = -1;
   float fixedStepFraction = -1.0f;
   int32_t totalFixedSteps = 0;
   float timeScaleToSet = -1.0f;
   bool isQuitToRequest = false;
};


ClockSystem&
AddClock(pk::World& world) {
   auto system = std::make_unique<ClockSystem>();
   ClockSystem& clock = *system;
   world.AddGameplaySystem(std::move(system));
   return clock;
}

}


TEST_CASE("The time scale scales the clock, and gameplay sees the unscaled frame too", "[scene][world][time]") {
   WorldFixture fixture;
   pk::World& world = fixture.world;
   ClockSystem& clock = AddClock(world);
   CHECK(world.GetTimeScale() == 1.0f);

   REQUIRE(world.SetTimeScale(0.5f));
   world.Update({}, 0.02f);
   CHECK_THAT(world.GetDeltaTime(), WithinAbs(0.01f, 1e-6f));
   CHECK_THAT(clock.deltaTime, WithinAbs(0.01f, 1e-6f));
   CHECK(clock.unscaledDeltaTime == 0.02f);

   SECTION("A scaled frame is limited, as an unscaled one is") {
      REQUIRE(world.SetTimeScale(10.0f));
      world.Update({}, 0.05f);
      CHECK(world.GetDeltaTime() == pk::World::MaxDeltaTime);
      CHECK(clock.unscaledDeltaTime == 0.05f);
   }

   SECTION("Negative and non-finite scales are refused") {
      CHECK_FALSE(world.SetTimeScale(-1.0f));
      CHECK_FALSE(world.SetTimeScale(std::numeric_limits<float>::quiet_NaN()));
      CHECK_FALSE(world.SetTimeScale(std::numeric_limits<float>::infinity()));
      CHECK(world.GetTimeScale() == 0.5f);
   }

   SECTION("A scale of 0 stops time, but gameplay still runs") {
      REQUIRE(world.SetTimeScale(0.0f));
      world.Update({}, 0.02f);
      CHECK(clock.updateCount == 2);
      CHECK(clock.deltaTime == 0.0f);
      CHECK(clock.unscaledDeltaTime == 0.02f);
   }

   SECTION("A paused world steps one scaled frame") {
      world.SetPaused(true);
      world.Step();
      world.Update({}, 0.02f);
      CHECK_THAT(world.GetDeltaTime(), WithinAbs(0.5f * pk::World::StepDeltaTime, 1e-6f));
      CHECK(clock.unscaledDeltaTime == pk::World::StepDeltaTime);
   }

   SECTION("Gameplay sets the scale for the next frame") {
      clock.timeScaleToSet = 2.0f;
      world.Update({}, 0.02f);
      CHECK_THAT(clock.deltaTime, WithinAbs(0.01f, 1e-6f));
      CHECK(world.GetTimeScale() == 2.0f);
      world.Update({}, 0.02f);
      CHECK_THAT(clock.deltaTime, WithinAbs(0.04f, 1e-6f));
   }

   SECTION("Stopping play puts the scale back to 1") {
      world.SetSimulating(false);
      CHECK(world.GetTimeScale() == 1.0f);
   }
}


TEST_CASE("Gameplay is given the fixed steps due each frame, carrying the remainder over", "[scene][world][time]") {
   WorldFixture fixture;
   pk::World& world = fixture.world;
   ClockSystem& clock = AddClock(world);
   CHECK(world.GetFixedDeltaTime() == pk::PhysicsWorld::FixedDeltaTime);

   REQUIRE(world.SetFixedDeltaTime(0.02f));
   // 0.027 s frames against 0.02 s steps: 0.027, 0.054, 0.081 and 0.108 seconds in all, so 1, 2,
   // 4 and 5 steps in all, taken 1, 1, 2 and 1 a frame, leaving 0.008 s towards the next. (Frame
   // lengths that land on a step exactly are avoided, as rounding may leave them a hair short.)
   const int32_t expected[] = {1, 1, 2, 1};
   for (const int32_t count : expected) {
      world.Update({}, 0.027f);
      CHECK(clock.fixedStepCount == count);
      CHECK(world.GetFixedStepCount() == count);
      CHECK(clock.fixedDeltaTime == 0.02f);
   }
   CHECK_THAT(clock.fixedStepFraction, WithinAbs(0.4f, 0.01f));

   SECTION("The fraction is how far the clock is into the next step") {
      world.Update({}, 0.005f);
      CHECK(clock.fixedStepCount == 0);
      CHECK_THAT(clock.fixedStepFraction, WithinAbs(0.65f, 0.01f));
   }

   SECTION("The time scale scales how often steps come, not how long they are") {
      REQUIRE(world.SetTimeScale(0.1f));
      clock.totalFixedSteps = 0;
      // 0.35 s of frames at a tenth of the speed: 0.035 s, which with the 0.008 s carried over
      // is 0.043 s, two steps.
      for (int frame = 0; frame < 7; ++frame) {
         world.Update({}, 0.05f);
      }
      CHECK(clock.totalFixedSteps == 2);
      CHECK(clock.fixedDeltaTime == 0.02f);
   }

   SECTION("No steps build up while paused or previewing") {
      world.SetPaused(true);
      for (int frame = 0; frame < 10; ++frame) {
         world.Update({}, 0.1f);
      }
      world.SetPaused(false);
      world.Update({}, 0.005f);
      CHECK(clock.fixedStepCount == 0);
   }

   SECTION("Stopping play empties the accumulator, but keeps the rate") {
      world.SetSimulating(false);
      world.SetSimulating(true);
      world.Update({}, 0.015f);
      CHECK(clock.fixedStepCount == 0);
      CHECK(world.GetFixedDeltaTime() == 0.02f);
   }
}


TEST_CASE("A frame takes at most MaxFixedStepsPerFrame fixed steps, dropping the rest", "[scene][world][time]") {
   WorldFixture fixture;
   pk::World& world = fixture.world;
   ClockSystem& clock = AddClock(world);
   REQUIRE(world.SetFixedDeltaTime(0.002f));

   // Fifty steps are due; eight are taken, and the rest are not carried over to the next frame.
   world.Update({}, 0.1f);
   CHECK(clock.fixedStepCount == pk::World::MaxFixedStepsPerFrame);
   world.Update({}, 0.001f);
   CHECK(clock.fixedStepCount == 0);
}


TEST_CASE("The fixed step must be between MinFixedDeltaTime and MaxFixedDeltaTime", "[scene][world][time]") {
   WorldFixture fixture;
   pk::World& world = fixture.world;
   CHECK_FALSE(world.SetFixedDeltaTime(0.0f));
   CHECK_FALSE(world.SetFixedDeltaTime(pk::World::MaxFixedDeltaTime * 2.0f));
   CHECK_FALSE(world.SetFixedDeltaTime(std::numeric_limits<float>::quiet_NaN()));
   CHECK(world.GetFixedDeltaTime() == pk::PhysicsWorld::FixedDeltaTime);
   CHECK(world.SetFixedDeltaTime(pk::World::MaxFixedDeltaTime));
}


TEST_CASE("Joint overrides are set over the animated pose, and their children follow", "[scene][world][animation]") {
   WorldFixture fixture;
   pk::World& world = fixture.world;
   // A chain of three joints up the Y axis, a metre apart, the tip scaled, to check that a joint
   // carried along keeps its scale.
   const pk::AssetId skeletonId{.High = 7, .Low = 1};
   std::vector<rtm::vqvf> restPose = {
      rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0f)),
      rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(1.0f)),
      rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(2.0f)),
   };
   fixture.assets.Add(skeletonId, pk::SkeletonAsset{.name = "Chain", .skeleton = pk::Skeleton({"Root", "Middle", "Tip"}, {pk::NoParent, 0, 1}, std::move(restPose))});
   pk::Scene& scene = world.GetScene();
   const pk::Entity entity = scene.CreateEntity("Chain");
   scene.Add<pk::SkeletonPose>(entity, pk::SkeletonPose{.Skeleton = skeletonId});
   world.Update({}, 0.02f);
   world.Update({}, 0.02f);
   REQUIRE(scene.Get<pk::SkeletonPose>(entity).ModelPose.size() == 3);

   // The middle joint is moved to (1, 1, 0) and turned a quarter turn about Z, which takes its
   // +Y to -X, so the tip, a metre up the middle joint's Y, is carried to (0, 1, 0).
   const rtm::quatf quarter = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 0.0f, 1.0f), 0.5f * 3.14159265f);
   pk::SkeletonPose& pose = scene.Get<pk::SkeletonPose>(entity);
   pose.JointOverrides.assign(3, std::nullopt);
   pose.JointOverrides[1] = rtm::vqv_set(quarter, rtm::vector_set(1.0f, 1.0f, 0.0f), rtm::vector_set(1.0f));
   world.Update({}, 0.02f);

   const auto checkPose = [&] {
      const pk::SkeletonPose& posed = scene.Get<pk::SkeletonPose>(entity);
      CHECK(rtm::vector_all_near_equal3(posed.ModelPose[0].translation, rtm::vector_zero(), 1e-5f));
      CHECK(rtm::vector_all_near_equal3(posed.ModelPose[1].translation, rtm::vector_set(1.0f, 1.0f, 0.0f), 1e-5f));
      CHECK(rtm::vector_all_near_equal3(posed.ModelPose[2].translation, rtm::vector_set(0.0f, 1.0f, 0.0f), 1e-5f));
      CHECK(rtm::quat_near_equal(posed.ModelPose[2].rotation, quarter, 1e-5f));
      CHECK(rtm::vector_all_near_equal3(posed.ModelPose[2].scale, rtm::vector_set(2.0f), 1e-5f));
   };
   checkPose();

   SECTION("Overrides are kept while paused, when gameplay does not run but the skeleton is posed") {
      world.SetPaused(true);
      world.Update({}, 0.02f);
      checkPose();
   }

   SECTION("Overrides are cleared when play stops") {
      world.SetSimulating(false);
      CHECK(scene.Get<pk::SkeletonPose>(entity).JointOverrides.empty());
      world.Update({}, 0.02f);
      CHECK(rtm::vector_all_near_equal3(scene.Get<pk::SkeletonPose>(entity).ModelPose[2].translation, rtm::vector_set(0.0f, 2.0f, 0.0f), 1e-5f));
   }

   SECTION("Overrides for another skeleton are dropped") {
      scene.Get<pk::SkeletonPose>(entity).JointOverrides.assign(5, std::nullopt);
      world.Update({}, 0.02f);
      CHECK(scene.Get<pk::SkeletonPose>(entity).JointOverrides.empty());
   }
}


TEST_CASE("Gameplay asks the world to quit, and the request lasts until play stops", "[scene][world]") {
   WorldFixture fixture;
   pk::World& world = fixture.world;
   ClockSystem& clock = AddClock(world);
   world.Update({}, 0.02f);
   CHECK_FALSE(world.IsQuitRequested());

   clock.isQuitToRequest = true;
   world.Update({}, 0.02f);
   CHECK(world.IsQuitRequested());
   // The world only remembers the request: it goes on running frames until its program stops it.
   world.Update({}, 0.02f);
   CHECK(clock.updateCount == 3);
   CHECK(world.IsQuitRequested());

   SECTION("Stopping play forgets it, so the next play starts afresh") {
      world.SetSimulating(false);
      CHECK_FALSE(world.IsQuitRequested());
   }

   SECTION("A program can take it back") {
      world.RequestQuit(false);
      CHECK_FALSE(world.IsQuitRequested());
   }
}
