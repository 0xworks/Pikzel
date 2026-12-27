#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Input/InputMap.h"
#include "Pikzel/Input/InputState.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/World.h"
#include "Pikzel/Scripting/ScriptApi.h"
#include "Pikzel/Scripting/ScriptHost.h"
#include "Pikzel/Scripting/ScriptSystem.h"
#include "Pikzel/UI/DefaultFont.h"
#include "Pikzel/UI/UiContext.h"

#include "Scripting/ScriptTestUtils.h"
#include "UI/TestFont.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_vector.hpp>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

// Scripts on entities, run by the ScriptSystem in a World, with the test script assembly built
// from tests/Scripting/TestScripts. The scripts report what they see through Log, which the tests
// capture. Like the ScriptHost tests, these start the real .NET runtime.

using namespace Pikzel;
using Catch::Matchers::Equals;

namespace {

std::filesystem::path
GetTestScriptsPath() {
   return Filesystem::GetExecutableDirectory() / "TestScripts" / "TestScripts.dll";
}


// A world running scripts, with the test script assembly loaded. The host is declared first, so
// that it outlives the world, whose script system destroys its instances when it goes.
struct ScriptFixture {
   static std::vector<InputAction> MakeActions() {
      return {
         {.name = "Jump", .bindings = {{.source = Key::Space}}},
         {.name = "Throttle", .type = InputActionType::Axis, .deadZone = 0.0f, .bindings = {{.source = Key::W}, {.source = Key::S, .scale = -1.0f}}},
         {.name = "Move", .type = InputActionType::Axis2D, .deadZone = 0.0f, .bindings = {
                                                                                {.source = Key::D, .component = InputAxisComponent::X},
                                                                                {.source = Key::A, .scale = -1.0f, .component = InputAxisComponent::X},
                                                                             }},
      };
   }

   ScriptHost host;
   TemporaryDirectory directory{"ScriptSystemTests"};
   JobPool backgroundJobs{{.name = "Background worker", .threadCount = 2}};
   AssetManager assets{{.directory = directory.GetPath()}, backgroundJobs};
   JobPool jobs;
   World world{assets, jobs, MakeActions()};
   ScriptSystem* scripts = nullptr;

   ScriptFixture() {
      REQUIRE(host.LoadGameAssembly(GetTestScriptsPath()));
      auto system = std::make_unique<ScriptSystem>(host, GetScriptTestComponents(), assets);
      scripts = system.get();
      world.AddGameplaySystem(std::move(system));
   }

   Scene& GetScene() {
      return world.GetScene();
   }

   Entity AddScripted(const std::string& name, const std::string& className, const Entity parent = {}) {
      const Entity entity = GetScene().CreateEntity(name, parent);
      GetScene().Add<Script>(entity, Script{.ClassName = className});
      return entity;
   }

   void Frame(InputFrame input = {}, const float deltaTime = 1.0f / 60.0f) {
      world.Update(std::move(input), deltaTime);
   }
};


InputFrame
WithKeysDown(std::initializer_list<Key> keys) {
   InputFrame frame;
   for (const Key key : keys) {
      frame.keysDown[static_cast<size_t>(key)] = true;
   }
   return frame;
}


bool
AreClose(const float a, const float b) {
   return std::abs(a - b) < 1e-5f;
}

}


TEST_CASE("Script classes are discovered in the game assembly", "[Scripting]") {
   ScriptHost host;
   CHECK(host.GetScriptClasses().empty());
   REQUIRE(host.LoadGameAssembly(GetTestScriptsPath()));

   const auto& classes = host.GetScriptClasses();
   CHECK(std::ranges::is_sorted(classes));
   for (const char* className : {"Tests.LifecycleScript", "Tests.EmptyScript", "Tests.TransformScript", "Tests.ThrowingScript"}) {
      CHECK(std::ranges::contains(classes, className));
   }
   // Abstract classes cannot be instantiated, so they are not offered.
   CHECK_FALSE(std::ranges::contains(classes, "Tests.AbstractScript"));

   // Loading again replaces the assembly, rather than adding to it.
   const std::size_t count = classes.size();
   REQUIRE(host.LoadGameAssembly(GetTestScriptsPath()));
   CHECK(host.GetScriptClasses().size() == count);
}


TEST_CASE("A missing game assembly fails to load cleanly", "[Scripting]") {
   ScriptHost host;
   const LogCapture capture;
   CHECK_FALSE(host.LoadGameAssembly(GetTestScriptsPath().parent_path() / "Missing.dll"));
   CHECK(host.GetScriptClasses().empty());
   CHECK(capture.Contains("LoadGameAssembly"));
}


TEST_CASE("Scripts are created, updated and destroyed in order", "[Scripting]") {
   ScriptFixture fixture;
   const LogCapture capture;
   const Entity cube = fixture.AddScripted("Cube", "Tests.LifecycleScript");

   fixture.Frame();
   fixture.Frame();
   CHECK_THAT(capture.GetMessages("Lifecycle"), Equals(std::vector<std::string>{"Lifecycle Cube OnCreate", "Lifecycle Cube OnUpdate", "Lifecycle Cube OnUpdate"}));

   SECTION("Removing the component destroys the instance") {
      fixture.GetScene().Remove<Script>(cube);
      fixture.Frame();
      CHECK(capture.GetMessages("Lifecycle").back() == "Lifecycle Cube OnDestroy");
      fixture.Frame();
      CHECK(capture.GetMessages("Lifecycle").size() == 4);
   }

   SECTION("Destroying the entity destroys the instance, after the entity has gone") {
      fixture.GetScene().DestroyEntity(cube);
      fixture.Frame();
      // The entity is gone by the time OnDestroy runs, so its name reads as empty.
      CHECK(capture.GetMessages("Lifecycle").back() == "Lifecycle  OnDestroy");
   }

   SECTION("Changing the class replaces the instance") {
      fixture.GetScene().Get<Script>(cube).ClassName = "Tests.EmptyScript";
      fixture.Frame();
      CHECK(capture.GetMessages("Lifecycle").back() == "Lifecycle Cube OnDestroy");
      CHECK(fixture.scripts->GetStatistics().createdCount == 1);
      CHECK(fixture.scripts->GetStatistics().destroyedCount == 1);
   }

   SECTION("Within a frame, instances are destroyed, then created, then updated") {
      fixture.GetScene().Remove<Script>(cube);
      fixture.AddScripted("Sphere", "Tests.LifecycleScript");
      fixture.Frame();
      const auto messages = capture.GetMessages("Lifecycle");
      REQUIRE(messages.size() == 6);
      CHECK_THAT(std::vector(messages.begin() + 3, messages.end()), Equals(std::vector<std::string>{"Lifecycle Cube OnDestroy", "Lifecycle Sphere OnCreate", "Lifecycle Sphere OnUpdate"}));
   }

   SECTION("Stopping play destroys every instance, while the scene is still there") {
      fixture.world.SetSimulating(false);
      CHECK(capture.GetMessages("Lifecycle").back() == "Lifecycle Cube OnDestroy");

      // Playing again creates a new instance.
      fixture.world.SetSimulating(true);
      fixture.Frame();
      CHECK_THAT(capture.GetMessages("Lifecycle"), Equals(std::vector<std::string>{"Lifecycle Cube OnCreate", "Lifecycle Cube OnUpdate", "Lifecycle Cube OnUpdate", "Lifecycle Cube OnDestroy", "Lifecycle Cube OnCreate", "Lifecycle Cube OnUpdate"}));
   }

   SECTION("Replacing the scene destroys every instance before the old scene goes") {
      fixture.world.SetScene(Scene{});
      CHECK(capture.GetMessages("Lifecycle").back() == "Lifecycle Cube OnDestroy");
   }
}


TEST_CASE("Scripts are run in one call per frame, however many there are", "[Scripting]") {
   ScriptFixture fixture;
   const ScriptStatistics& statistics = fixture.scripts->GetStatistics();

   // Nothing to run, nothing called.
   fixture.Frame();
   CHECK(statistics.managedCallCount == 0);

   constexpr uint32_t count = 200;
   for (uint32_t i = 0; i < count; ++i) {
      fixture.AddScripted("Entity", "Tests.EmptyScript");
   }
   // One call for the updates, one for the events and late updates, after physics.
   fixture.Frame();
   CHECK(statistics.managedCallCount == 2);
   CHECK(statistics.createdCount == count);
   CHECK(statistics.updatedCount == count);
   CHECK(statistics.destroyedCount == 0);

   fixture.Frame();
   CHECK(statistics.managedCallCount == 4);
   CHECK(statistics.createdCount == 0);
   CHECK(statistics.updatedCount == count);

   // Stopping destroys them all in one call too.
   fixture.world.SetSimulating(false);
   CHECK(statistics.managedCallCount == 5);
   CHECK(statistics.destroyedCount == count);
}


TEST_CASE("OnLateUpdate runs after every script's OnUpdate, each frame, with the frame's time", "[Scripting]") {
   ScriptFixture fixture;
   const LogCapture capture;
   fixture.AddScripted("A", "Tests.LateUpdateScript");
   fixture.AddScripted("B", "Tests.LateUpdateScript");

   // The scene lists B first, so both phases run B, then A.
   fixture.Frame({}, 0.025f);
   fixture.Frame({}, 0.025f);
   CHECK_THAT(capture.GetMessages("Late "), Equals(std::vector<std::string>{
                                               "Late B OnUpdate",
                                               "Late A OnUpdate",
                                               "Late B OnLateUpdate 0.025",
                                               "Late A OnLateUpdate 0.025",
                                               "Late B OnUpdate",
                                               "Late A OnUpdate",
                                               "Late B OnLateUpdate 0.025",
                                               "Late A OnLateUpdate 0.025",
                                            }));
}


TEST_CASE("A stale entity handle is rejected", "[Scripting]") {
   ScriptFixture fixture;
   const LogCapture capture;
   Scene& scene = fixture.GetScene();
   fixture.AddScripted("Holder", "Tests.StaleHandleScript");
   const Entity target = scene.CreateEntity("Target");

   fixture.Frame();
   CHECK_THAT(capture.GetMessages("StaleHandle"), Equals(std::vector<std::string>{"StaleHandle found=True", "StaleHandle valid=True name='Target'"}));
   CHECK(rtm::vector_get_x(scene.Get<Transform>(target).Translation) == 5.0f);

   // A new entity takes the destroyed one's slot, with a new version.
   scene.DestroyEntity(target);
   const Entity other = scene.CreateEntity("Other");
   REQUIRE(other.GetIndex() == target.GetIndex());

   fixture.Frame();
   fixture.Frame();
   CHECK(capture.GetMessages("StaleHandle").back() == "StaleHandle valid=False name=''");
   CHECK(rtm::vector_get_x(scene.Get<Transform>(other).Translation) == 0.0f);
   // Reported once, not every frame.
   CHECK(capture.GetMessages("stale entity handle").size() == 1);
}


TEST_CASE("Scripts find each other's scripts", "[Scripting]") {
   ScriptFixture fixture;
   const LogCapture capture;
   fixture.AddScripted("Seeker", "Tests.SeekerScript");
   const Entity target = fixture.AddScripted("Target", "Tests.TargetScript");
   fixture.AddScripted("Thrower", "Tests.ThrowingScript");
   fixture.GetScene().CreateEntity("Bare");

   for (int frame = 0; frame < 3; ++frame) {
      fixture.Frame();
   }
   // A destroyed entity's script is no longer found.
   fixture.GetScene().DestroyEntity(target);
   fixture.Frame();

   std::vector<std::string> messages = capture.GetMessages("Seek ");
   REQUIRE(messages.size() == 4);
   // Whether the thrower is found on frame 2 depends on whether it has thrown yet that frame.
   messages[1] = messages[1].substr(0, messages[1].find(" thrower="));
   CHECK_THAT(messages, Equals(std::vector<std::string>{
                           "Seek 1 typed=True hits=1 interface=True base=True wrong=False thrower=True bare=False null=False",
                           "Seek 2 typed=True hits=2 interface=True base=True wrong=False",
                           // The thrower has been disabled: its script is no longer offered.
                           "Seek 3 typed=True hits=3 interface=True base=True wrong=False thrower=False bare=False null=False",
                           "Seek 4 typed=False hits=0 interface=False base=False wrong=False thrower=False bare=False null=False",
                        }));
   // Looking up is not using: nothing about stale handles or missing scripts is logged.
   CHECK_FALSE(capture.Contains("stale entity handle"));
}


TEST_CASE("Script handles from another session are stale", "[Scripting]") {
   Scene scene;
   const InputMap actions;
   JobPool jobs;
   PhysicsWorld physics(jobs);
   std::unordered_set<uint64_t> reported;
   std::set<std::pair<uint64_t, int32_t>> reportedMissing;
   std::vector<Entity> pendingDestroys;
   std::vector<Entity> queryResults;
   const Entity entity = scene.CreateEntity();

   CameraSystem cameras;
   const ScriptContext context{.scene = scene, .actions = actions, .physics = physics, .cameras = cameras, .session = 2, .reportedStaleHandles = reported, .reportedMissingComponents = reportedMissing, .pendingDestroys = pendingDestroys, .queryResults = queryResults};
   CHECK(FromScriptHandle(context, ToScriptHandle(entity, 2)) == entity);
   CHECK(FromScriptHandle(context, ToScriptHandle(entity, 1)).IsNull());
   CHECK(FromScriptHandle(context, 0).IsNull());
   CHECK(ToScriptHandle({}, 2) == 0);
}


TEST_CASE("Transforms round-trip between C# and the engine", "[Scripting]") {
   // The shared types are packed floats, in System.Numerics' order (checked again by the managed
   // side when the host starts, against System.Numerics itself).
   STATIC_CHECK(sizeof(ScriptTransform) == 40);
   STATIC_CHECK(offsetof(ScriptQuaternion, w) == 12);

   ScriptFixture fixture;
   const LogCapture capture;
   Scene& scene = fixture.GetScene();
   const Entity parent = scene.CreateEntity("Parent");
   scene.Get<Transform>(parent).Translation = rtm::vector_set(10.0f, 0.0f, 0.0f);
   const Entity child = fixture.AddScripted("Child", "Tests.TransformScript", parent);

   fixture.Frame();

   // What the script set in OnCreate, component by component. The rotation was combined in C#
   // with Quaternion.Concatenate(first, second), which must be the engine's quat_mul(first,
   // second): first, then second.
   const Transform& transform = scene.Get<Transform>(child);
   CHECK(rtm::vector_get_x(transform.Translation) == 1.0f);
   CHECK(rtm::vector_get_y(transform.Translation) == 2.0f);
   CHECK(rtm::vector_get_z(transform.Translation) == 3.0f);
   CHECK(rtm::vector_get_x(transform.Scale) == 2.0f);
   CHECK(rtm::vector_get_y(transform.Scale) == 3.0f);
   CHECK(rtm::vector_get_z(transform.Scale) == 4.0f);

   const rtm::quatf first = rtm::quat_normalize(rtm::quat_set(0.1f, 0.2f, 0.3f, 0.9f));
   const rtm::quatf second = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 0.5f);
   const rtm::quatf expected = rtm::quat_mul(first, second);
   CHECK(AreClose(rtm::quat_get_x(transform.Rotation), rtm::quat_get_x(expected)));
   CHECK(AreClose(rtm::quat_get_y(transform.Rotation), rtm::quat_get_y(expected)));
   CHECK(AreClose(rtm::quat_get_z(transform.Rotation), rtm::quat_get_z(expected)));
   CHECK(AreClose(rtm::quat_get_w(transform.Rotation), rtm::quat_get_w(expected)));

   // What the script read back in OnUpdate: its local transform, and its world one, offset by the
   // parent's translation.
   const auto messages = capture.GetMessages("Transform ");
   REQUIRE(messages.size() == 2);
   CHECK(messages[0].starts_with("Transform local T=(1.000,2.000,3.000)"));
   CHECK(messages[0].ends_with("S=(2.000,3.000,4.000)"));
   CHECK(messages[1].starts_with("Transform world T=(11.000,2.000,3.000)"));

   // A change made by the engine is what the script reads next.
   scene.Get<Transform>(child).Translation = rtm::vector_set(7.0f, 8.0f, 9.0f);
   scene.Get<Transform>(child).Rotation = rtm::quat_set(0.0f, 0.0f, 0.0f, 1.0f);
   fixture.Frame();
   CHECK(capture.GetMessages("Transform local").back() == "Transform local T=(7.000,8.000,9.000) R=(0.000,0.000,0.000,1.000) S=(2.000,3.000,4.000)");

   SECTION("Setting a world translation sets the local one that gives it") {
      const Entity mover = fixture.AddScripted("MoveInWorld", "Tests.TransformScript", parent);
      fixture.Frame();
      const Transform world = scene.ComputeWorldTransform(mover);
      CHECK(AreClose(rtm::vector_get_x(world.Translation), 0.0f));
      CHECK(AreClose(rtm::vector_get_y(world.Translation), 10.0f));
      CHECK(AreClose(rtm::vector_get_z(world.Translation), 0.0f));
      CHECK(AreClose(rtm::vector_get_x(scene.Get<Transform>(mover).Translation), -10.0f));
   }
}


TEST_CASE("Scripts read input actions", "[Scripting]") {
   ScriptFixture fixture;
   const LogCapture capture;
   fixture.AddScripted("Player", "Tests.InputScript");

   fixture.Frame(WithKeysDown({Key::Space, Key::W, Key::D}));
   fixture.Frame(WithKeysDown({Key::Space, Key::S}));
   fixture.Frame();
   CHECK_THAT(capture.GetMessages("Input "), Equals(std::vector<std::string>{
                                                "Input down=True pressed=True released=False throttle=1.00 move=(1.00,0.00)",
                                                "Input down=True pressed=False released=False throttle=-1.00 move=(0.00,0.00)",
                                                "Input down=False pressed=False released=True throttle=0.00 move=(0.00,0.00)",
                                             }));
}


TEST_CASE("Scripts read and switch the active camera", "[Scripting]") {
   ScriptFixture fixture;
   const LogCapture capture;
   Scene& scene = fixture.GetScene();
   scene.Add<Camera>(scene.CreateEntity("Main Camera"), Camera{.IsPrimary = true});
   const Entity cutscene = scene.CreateEntity("Cutscene Camera");
   scene.Add<Camera>(cutscene);
   const Entity vehicle = scene.CreateEntity("Vehicle Camera");
   scene.Add<Camera>(vehicle);
   fixture.AddScripted("Director", "Tests.CameraScript");

   fixture.Frame();
   // The script's push is the engine's: what the renderer would draw through.
   CHECK(fixture.world.GetCameras().GetActiveCamera(scene) == cutscene);
   fixture.Frame();
   CHECK(fixture.world.GetCameras().GetActiveCamera(scene) == vehicle);
   fixture.Frame();
   CHECK(fixture.world.GetCameras().GetStack().empty());

   CHECK_THAT(capture.GetMessages("Cameras "), Equals(std::vector<std::string>{
                                                  "Cameras 1 active=Main Camera",
                                                  "Cameras 1 pushed=Cutscene Camera",
                                                  "Cameras 2 active=Vehicle Camera",
                                                  "Cameras 3 active=Main Camera",
                                               }));
   CHECK(capture.Contains("A script pushed entity 'Director', which has no Camera"));
}


TEST_CASE("Scripts draw debug lines for one frame", "[Scripting]") {
   ScriptFixture fixture;
   fixture.AddScripted("Drawer", "Tests.DebugDrawScript");
   CHECK(fixture.scripts->GetDebugLines().empty());

   // The line, as given, and the cross's three; the line that is not finite is refused.
   fixture.Frame();
   const std::span<const DebugLine> first = fixture.scripts->GetDebugLines();
   REQUIRE(first.size() == 4);
   CHECK(AreClose(rtm::vector_get_x(first[0].from), 1.0f));
   CHECK(AreClose(rtm::vector_get_y(first[0].from), 2.0f));
   CHECK(AreClose(rtm::vector_get_z(first[0].from), 3.0f));
   CHECK(AreClose(rtm::vector_get_x(first[0].to), 4.0f));
   CHECK(AreClose(rtm::vector_get_z(first[0].to), 6.0f));
   CHECK(first[0].color == std::array{0.25f, 0.5f, 0.75f, 0.5f});
   CHECK(AreClose(rtm::vector_get_x(first[1].from), -1.0f));
   CHECK(AreClose(rtm::vector_get_x(first[1].to), 1.0f));

   // The next frame's scripts start from nothing.
   fixture.Frame();
   const std::span<const DebugLine> second = fixture.scripts->GetDebugLines();
   REQUIRE(second.size() == 1);
   CHECK(AreClose(rtm::vector_get_y(second[0].to), 1.0f));

   // Paused, scripts do not run, and the last frame's lines stay.
   fixture.world.SetPaused(true);
   fixture.Frame();
   CHECK(fixture.scripts->GetDebugLines().size() == 1);

   // Stopping play clears them.
   fixture.scripts->Reset();
   CHECK(fixture.scripts->GetDebugLines().empty());
}


TEST_CASE("Scripts read the clock", "[Scripting]") {
   ScriptFixture fixture;
   const LogCapture capture;
   fixture.AddScripted("Clock", "Tests.TimeScript");

   fixture.Frame({}, 0.05f);
   fixture.Frame({}, 0.05f);
   CHECK(capture.GetMessages("Time ").back() == "Time delta=0.050 argument=0.050 elapsed=0.100");
}


TEST_CASE("A script that throws is disabled, and the others keep running", "[Scripting]") {
   ScriptFixture fixture;
   const LogCapture capture;
   fixture.AddScripted("Bad", "Tests.ThrowingScript");
   fixture.AddScripted("Good", "Tests.LifecycleScript");
   fixture.AddScripted("Unknown", "Tests.NoSuchScript");

   fixture.Frame();
   fixture.Frame();
   fixture.Frame();
   fixture.Frame();

   // It threw in its second update, and was never called again.
   CHECK_THAT(capture.GetMessages("Throwing update"), Equals(std::vector<std::string>{"Throwing update 1", "Throwing update 2"}));
   const auto errors = capture.GetMessages("has been disabled");
   REQUIRE(errors.size() == 1);
   CHECK(errors[0].starts_with("Script Tests.ThrowingScript on entity 'Bad' threw in OnUpdate, and has been disabled: System.InvalidOperationException: Deliberate failure"));

   // An unknown class is reported once, and runs nothing.
   CHECK(capture.GetMessages("Tests.NoSuchScript").size() == 1);

   // The other script ran every frame, and stopping still reaches it, but not the disabled one.
   CHECK(capture.GetMessages("Lifecycle Good OnUpdate").size() == 4);
   fixture.world.SetSimulating(false);
   CHECK(capture.GetMessages("Lifecycle Good OnDestroy").size() == 1);
}


TEST_CASE("Scripts do not run in edit mode, or while paused", "[Scripting]") {
   ScriptFixture fixture;
   const LogCapture capture;
   fixture.AddScripted("Cube", "Tests.LifecycleScript");

   // Previewing, as an editor does while a scene is edited.
   fixture.world.SetSimulating(false);
   fixture.Frame();
   fixture.Frame();
   CHECK(fixture.scripts->GetStatistics().managedCallCount == 0);
   CHECK(capture.GetMessages("Lifecycle").empty());

   // Playing, then paused: created and updated once, then frozen.
   fixture.world.SetSimulating(true);
   fixture.Frame();
   fixture.world.SetPaused(true);
   fixture.Frame();
   fixture.Frame();
   CHECK(capture.GetMessages("Lifecycle").size() == 2);

   // A step runs one frame.
   fixture.world.Step();
   fixture.Frame();
   CHECK(capture.GetMessages("Lifecycle").size() == 3);
}


TEST_CASE("Scripts take the frame's fixed steps in one call, every script each step, before OnUpdate", "[Scripting][Time]") {
   ScriptFixture fixture;
   const LogCapture capture;
   REQUIRE(fixture.world.SetFixedDeltaTime(0.02f));
   fixture.AddScripted("A", "Tests.FixedStepScript");
   fixture.AddScripted("B", "Tests.FixedStepScript");

   // 0.027 s frames against 0.02 s steps take 1, 1 and then 2 steps (see the World tests). The
   // scripts run in the update list's order, the scene's, which lists B first.
   fixture.Frame({}, 0.027f);
   CHECK_THAT(capture.GetMessages("Fixed "), Equals(std::vector<std::string>{
                                                "Fixed B step=0.020 time=0.020",
                                                "Fixed A step=0.020 time=0.020",
                                                "Fixed B update fraction=0.35",
                                                "Fixed A update fraction=0.35",
                                             }));
   fixture.Frame({}, 0.027f);
   const uint64_t callsBefore = fixture.scripts->GetStatistics().managedCallCount;
   const std::size_t messagesBefore = capture.GetMessages("Fixed ").size();
   fixture.Frame({}, 0.027f);
   const std::vector<std::string> messages = capture.GetMessages("Fixed ");
   CHECK_THAT(std::vector(messages.begin() + static_cast<std::ptrdiff_t>(messagesBefore), messages.end()), Equals(std::vector<std::string>{
                                                                                                              "Fixed B step=0.020 time=0.020",
                                                                                                              "Fixed A step=0.020 time=0.020",
                                                                                                              "Fixed B step=0.020 time=0.020",
                                                                                                              "Fixed A step=0.020 time=0.020",
                                                                                                              "Fixed B update fraction=0.05",
                                                                                                              "Fixed A update fraction=0.05",
                                                                                                           }));
   CHECK(fixture.scripts->GetStatistics().fixedStepCount == 2);
   CHECK(fixture.scripts->GetStatistics().managedCallCount == callsBefore + 2);

   SECTION("A frame with no step due calls no OnFixedUpdate") {
      fixture.Frame({}, 0.005f);
      CHECK(capture.GetMessages("step=").size() == 8);
      CHECK(fixture.scripts->GetStatistics().fixedStepCount == 0);
   }
}


TEST_CASE("A script that throws in a fixed step takes no more steps", "[Scripting][Time]") {
   ScriptFixture fixture;
   const LogCapture capture;
   REQUIRE(fixture.world.SetFixedDeltaTime(0.02f));
   fixture.AddScripted("Bad", "Tests.ThrowingFixedStepScript");
   fixture.AddScripted("Good", "Tests.FixedStepScript");

   // Two steps are due in the first frame.
   fixture.Frame({}, 0.045f);
   CHECK(capture.GetMessages("ThrowingFixed step").size() == 1);
   CHECK(capture.GetMessages("threw in OnFixedUpdate, and has been disabled").size() == 1);
   CHECK(capture.GetMessages("Fixed Good step=").size() == 2);
}


TEST_CASE("Scripts read the time scale and set it for the next frame", "[Scripting][Time]") {
   ScriptFixture fixture;
   const LogCapture capture;
   fixture.AddScripted("Clock", "Tests.TimeScaleScript");

   fixture.Frame({}, 0.02f);
   fixture.Frame({}, 0.02f);
   CHECK_THAT(capture.GetMessages("TimeScale "), Equals(std::vector<std::string>{
                                                    "TimeScale delta=0.020 unscaled=0.020 scale=1.00",
                                                    // The negative scale was refused.
                                                    "TimeScale set=0.50",
                                                    "TimeScale delta=0.010 unscaled=0.020 scale=0.50",
                                                 }));
   CHECK(capture.Contains("negative or not finite"));
   CHECK(fixture.world.GetTimeScale() == 0.5f);

   // Stopping play puts it back.
   fixture.world.SetSimulating(false);
   CHECK(fixture.world.GetTimeScale() == 1.0f);
}


TEST_CASE("Scripts find a skeleton's joints, read them, and override them", "[Scripting][Animation]") {
   ScriptFixture fixture;
   const LogCapture capture;
   // A chain of three joints up the Y axis, a metre apart.
   const AssetId skeletonId{.High = 9, .Low = 1};
   std::vector<rtm::vqvf> restPose = {
      rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0f)),
      rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(1.0f)),
      rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(1.0f)),
   };
   fixture.assets.Add(skeletonId, SkeletonAsset{.name = "Chain", .skeleton = Skeleton({"Root", "Middle", "Tip"}, {NoParent, 0, 1}, std::move(restPose))});
   Scene& scene = fixture.GetScene();
   const Entity entity = scene.CreateEntity("Chain");
   scene.Add<SkeletonPose>(entity, SkeletonPose{.Skeleton = skeletonId});
   scene.Add<Script>(entity, Script{.ClassName = "Tests.SkeletonScript"});
   const auto tip = [&] {
      return scene.Get<SkeletonPose>(entity).ModelPose[2].translation;
   };

   // The skeleton loads in the first frame, and is first posed in the next: the script sees its
   // joints from the frame after.
   for (int frame = 0; frame < 10 && capture.GetMessages("Skeleton count").empty(); ++frame) {
      fixture.Frame();
   }
   CHECK_THAT(capture.GetMessages("Skeleton "), Equals(std::vector<std::string>{
                                                   "Skeleton count=3 middle=1 missing=-1 name=Tip none=null",
                                                   "Skeleton before=(0.00,1.00,0.00)",
                                                   // Read back in the same frame, before animation has applied it.
                                                   "Skeleton after=(1.00,1.00,0.00)",
                                                   "Skeleton outOfRange=False nan=False read=True middle=(1.00,1.00,0.00)",
                                                }));
   CHECK(capture.Contains("named joint 5 of a skeleton with 3 joints"));
   CHECK(capture.Contains("joint transform that is not finite"));
   // The tip, not overridden, follows the middle joint.
   CHECK(rtm::vector_all_near_equal3(tip(), rtm::vector_set(1.0f, 2.0f, 0.0f), 1e-5f));

   // The whole skeleton in one call.
   fixture.Frame();
   CHECK(rtm::vector_all_near_equal3(tip(), rtm::vector_set(0.0f, 0.0f, 2.0f), 1e-5f));

   // Overrides last until cleared: paused, scripts do not run, and the pose holds.
   fixture.world.SetPaused(true);
   fixture.Frame();
   CHECK(rtm::vector_all_near_equal3(tip(), rtm::vector_set(0.0f, 0.0f, 2.0f), 1e-5f));
   fixture.world.SetPaused(false);

   // Cleared, the skeleton is animated again: here, its rest pose.
   fixture.Frame();
   fixture.Frame();
   CHECK(scene.Get<SkeletonPose>(entity).JointOverrides.empty());
   CHECK(rtm::vector_all_near_equal3(tip(), rtm::vector_set(0.0f, 2.0f, 0.0f), 1e-5f));
}


TEST_CASE("Scripts are told of their Animator's events, in the frame it passes them", "[Scripting][Animation]") {
   ScriptFixture fixture;
   const LogCapture capture;
   const AssetId skeletonId{.High = 9, .Low = 2};
   const AssetId clipId{.High = 9, .Low = 3};
   fixture.assets.Add(skeletonId, SkeletonAsset{.name = "Single", .skeleton = Skeleton({"Root"}, {NoParent}, {rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0f))})});
   // Half a second of standing still, looping, with a step a fifth of the way in and a plant three
   // fifths of the way.
   fixture.assets.Add(clipId, ClipAsset{.name = "Walk", .skeleton = skeletonId, .clip = Clip(0.5f, 2, {ClipJoint{}}, {}, {}, {}, {}, {{.name = "Step", .time = 0.1f}, {.name = "Plant", .time = 0.3f}})});
   Scene& scene = fixture.GetScene();
   const auto addCharacter = [&](const std::string& name) {
      const Entity character = scene.CreateEntity(name);
      scene.Add<SkeletonPose>(character, SkeletonPose{.Skeleton = skeletonId});
      scene.Add<Animator>(character, Animator{.Clip = clipId});
      return character;
   };
   const Entity walker = addCharacter("Walker");
   scene.Add<Script>(walker, Script{.ClassName = "Tests.AnimationEventScript"});
   // Passes the same events, but has no script to tell.
   addCharacter("Bystander");

   // Each event is told in the frame the Animator passed it, so the number told each frame is
   // the number the Animator lists after it.
   std::size_t told = 0;
   for (int frame = 0; frame < 120 && told < 4; ++frame) {
      fixture.Frame();
      const std::size_t passed = scene.Get<Animator>(walker).Events.size();
      const std::size_t nowTold = capture.GetMessages("AnimationEvent ").size();
      CHECK(nowTold - told == passed);
      CHECK(fixture.scripts->GetStatistics().animationEventCount == passed);
      told = nowTold;
   }
   const std::string clip = "00000000000000090000000000000003";
   CHECK_THAT(capture.GetMessages("AnimationEvent "), Equals(std::vector<std::string>{
                                                         "AnimationEvent Walker Clip Step clip=" + clip,
                                                         "AnimationEvent Walker Clip Plant clip=" + clip,
                                                         "AnimationEvent Walker Clip Step clip=" + clip,
                                                         "AnimationEvent Walker Clip Plant clip=" + clip,
                                                      }));
}


TEST_CASE("Scripts are told how much of the frame a state entered has played", "[Scripting][Animation]") {
   ScriptFixture fixture;
   const LogCapture capture;
   const AssetId skeletonId{.High = 9, .Low = 2};
   const AssetId clipId{.High = 9, .Low = 3};
   const AssetId graphId{.High = 9, .Low = 4};
   fixture.assets.Add(skeletonId, SkeletonAsset{.name = "Single", .skeleton = Skeleton({"Root"}, {NoParent}, {rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0f))})});
   fixture.assets.Add(clipId, ClipAsset{.name = "Move", .skeleton = skeletonId, .clip = Clip(0.5f, 2, {ClipJoint{}}, {}, {}, {})});
   // A move of half a second, played once, that cuts to running at its very end.
   const AnimationGraphNode move{.clip = 0, .value = 0, .state = 0, .isLooping = false};
   const AnimationGraphNode run{.clip = 0, .value = 0, .state = 1};
   const AnimationGraphNode machine{.kind = AnimationNodeKind::StateMachine, .stateMachine = 0};
   const AnimationStateMachine states{
      .states = {{.node = 0, .firstTransition = 0, .transitionCount = 1, .name = "Move"}, {.node = 1, .firstTransition = 1, .name = "Run"}},
      .transitions = {{.target = 1, .duration = 0.2f, .blend = TransitionBlend::Inertialize, .isAtEnd = true}},
      .firstAnyStateTransition = 1,
      .firstEntryTransition = 1,
   };
   fixture.assets.Add(graphId, AnimationGraphAsset{.name = "Moves", .graph = CompiledAnimationGraph({move, run, machine}, 2, {clipId}, {}, {1.0f}, {}, {}, {}, {states})});
   Scene& scene = fixture.GetScene();
   const Entity runner = scene.CreateEntity("Runner");
   scene.Add<SkeletonPose>(runner, SkeletonPose{.Skeleton = skeletonId});
   // At twice the speed, the move takes 0.25 s of game time.
   scene.Add<Animator>(runner, Animator{.Graph = graphId, .Speed = 2.0f});
   scene.Add<Script>(runner, Script{.ClassName = "Tests.AnimationEventScript"});

   // The third frame of 0.1 s plays the move's last 0.05 s, then running for 0.05 s: game time,
   // not the graph's, which is twice that.
   for (int frame = 0; frame < 3; ++frame) {
      CHECK(capture.GetMessages("TimeInState ").empty());
      fixture.Frame({}, 0.1f);
   }
   CHECK_THAT(capture.GetMessages("TimeInState "), Equals(std::vector<std::string>{"TimeInState 50 ms"}));
}


TEST_CASE("Scripts draw the UI, laid out in the world's view", "[Scripting][UI]") {
   ScriptFixture fixture;
   const LogCapture capture;
   fixture.assets.Add(GetDefaultFontId(), FontAsset{.name = "Noto Sans", .font = GetTestFont()});
   // Half of 1080 tall, so the screen is 1920 by 1080 units.
   fixture.world.GetUi().SetViewSize(960.0f, 540.0f);
   fixture.AddScripted("Hud", "Tests.HudScript");

   fixture.Frame();
   CHECK_THAT(capture.GetMessages("Hud "), Equals(std::vector<std::string>{"Hud screen=1920x1080 measured=True"}));
   // The panel, then the text; the image has no texture, so it is not drawn.
   const UiDrawList& drawList = fixture.world.GetUi().GetDrawList();
   REQUIRE(drawList.GetCommands().size() == 2);
   CHECK(drawList.GetCommands()[0].source == UiTextureSource::White);
   CHECK(drawList.GetCommands()[1].source == UiTextureSource::Font);
   CHECK(drawList.GetCommands()[1].asset == GetDefaultFontId());
   CHECK(drawList.GetCommands()[1].outline.width == 0.05f);
   // The panel's right edge is 20 units, 10 pixels, in from the view's.
   CHECK(drawList.GetVertices()[1].x == 950.0f);

   // Each frame draws afresh, rather than adding to the last.
   fixture.Frame();
   CHECK(fixture.world.GetUi().GetDrawList().GetCommands().size() == 2);

   // Stopping play clears it.
   fixture.world.SetSimulating(false);
   CHECK(fixture.world.GetUi().GetDrawList().IsEmpty());
}


TEST_CASE("Scripts draw menus that the UI's input actions work", "[Scripting][UI]") {
   ScriptFixture fixture;
   const LogCapture capture;
   fixture.assets.Add(GetDefaultFontId(), FontAsset{.name = "Noto Sans", .font = GetTestFont()});
   fixture.world.GetUi().SetViewSize(960.0f, 540.0f);
   fixture.AddScripted("Menu", "Tests.MenuScript");

   // Resume takes the focus, so the UI wants the input, and the cursor is asked for.
   fixture.Frame();
   CHECK(fixture.world.GetUi().GetFocusedId() == fixture.world.GetUi().GetId("Resume"));
   CHECK(fixture.world.GetUi().IsCursorVisible());
   CHECK_THAT(capture.GetMessages("Menu "), Equals(std::vector<std::string>{"Menu wantsInput=True cancel=False"}));

   // Down, then Enter: the default "UI Navigate" and "UI Submit" actions click Quit.
   InputFrame down;
   down.keysDown[static_cast<size_t>(Key::Down)] = true;
   down.keysPressed[static_cast<size_t>(Key::Down)] = true;
   fixture.Frame(down);
   fixture.Frame();
   InputFrame enter;
   enter.keysDown[static_cast<size_t>(Key::Enter)] = true;
   enter.keysPressed[static_cast<size_t>(Key::Enter)] = true;
   fixture.Frame(enter);
   CHECK(capture.GetMessages("Menu clicked") == std::vector<std::string>{"Menu clicked Quit"});

   // Down again reaches the row of slots. Their two Load buttons have IDs of their own, so only
   // the one focused is clicked.
   fixture.Frame();
   fixture.Frame(down);
   fixture.Frame();
   fixture.Frame(enter);
   const std::vector<std::string> clicks = capture.GetMessages("Menu clicked");
   REQUIRE(clicks.size() == 2);
   CHECK(clicks[1].starts_with("Menu clicked Load "));

   // Escape is "UI Cancel".
   InputFrame escape;
   escape.keysDown[static_cast<size_t>(Key::Escape)] = true;
   escape.keysPressed[static_cast<size_t>(Key::Escape)] = true;
   fixture.Frame(escape);
   CHECK(capture.GetMessages("Menu wantsInput").back() == "Menu wantsInput=True cancel=True");

   // Stopping play forgets the focus and hides the cursor.
   fixture.world.SetSimulating(false);
   CHECK(fixture.world.GetUi().GetFocusedId() == 0);
   CHECK_FALSE(fixture.world.GetUi().IsCursorVisible());
}


TEST_CASE("Scripts drawing the UI with an anchor that does not exist are refused", "[Scripting][UI]") {
   ScriptFixture fixture;
   const LogCapture capture;
   fixture.world.GetUi().SetViewSize(960.0f, 540.0f);
   fixture.AddScripted("Bad", "Tests.BadAnchorScript");

   fixture.Frame();
   CHECK(fixture.world.GetUi().GetDrawList().IsEmpty());
}
