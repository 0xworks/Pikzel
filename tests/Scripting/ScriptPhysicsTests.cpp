#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Physics/RagdollDefinition.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/Components/Ragdoll.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/World.h"
#include "Pikzel/Scripting/ScriptHost.h"
#include "Pikzel/Scripting/ScriptSystem.h"

#include "Scripting/ScriptTestUtils.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_vector.hpp>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <cstddef>
#include <format>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The physics API and events from C# scripts, with the scripts in
// tests/Scripting/TestScripts/PhysicsTestScripts.cs, run by a ScriptSystem in a World whose physics
// steps once a frame (frames are exactly one fixed step long). The scripts report what they see
// through Log, which the tests capture.

using namespace Pikzel;
using Catch::Matchers::Equals;
using Catch::Matchers::WithinAbs;

namespace {

constexpr float FrameTime = PhysicsWorld::FixedDeltaTime;


struct PhysicsScriptFixture {
   ScriptHost host;
   TemporaryDirectory directory{"ScriptPhysicsTests"};
   JobPool backgroundJobs{{.name = "Background worker", .threadCount = 2}};
   AssetManager assets{{.directory = directory.GetPath()}, backgroundJobs};
   JobPool jobs;
   World world{assets, jobs, {}};
   ScriptSystem* scripts = nullptr;

   PhysicsScriptFixture() {
      REQUIRE(host.LoadGameAssembly(Filesystem::GetExecutableDirectory() / "TestScripts" / "TestScripts.dll"));
      auto system = std::make_unique<ScriptSystem>(host, GetScriptTestComponents(), assets);
      scripts = system.get();
      world.AddGameplaySystem(std::move(system));
   }

   Scene& GetScene() {
      return world.GetScene();
   }

   const PhysicsWorld& GetPhysics() {
      return world.GetPhysics();
   }

   // A box collider named name, centred at position, static unless given a RigidBody, with the
   // given script class (none if empty).
   Entity AddBox(const std::string& name, const rtm::vector4f position, const rtm::vector4f halfExtents, const std::string& className = {}) {
      Scene& scene = GetScene();
      const Entity entity = scene.CreateEntity(name);
      scene.Get<Transform>(entity).Translation = position;
      scene.Add<Collider>(entity, Collider{.HalfExtents = halfExtents});
      if (!className.empty()) {
         scene.Add<Script>(entity, Script{.ClassName = className});
      }
      return entity;
   }

   Entity AddDynamicBox(const std::string& name, const rtm::vector4f position, const float halfExtent, const std::string& className = {}) {
      const Entity entity = AddBox(name, position, rtm::vector_set(halfExtent), className);
      GetScene().Add<RigidBody>(entity);
      return entity;
   }

   // A 10 m square slab on the Static layer, with its top at y = 0.
   Entity AddFloor(const std::string& className = {}) {
      const Entity floor = AddBox("Floor", rtm::vector_set(0.0f, -0.5f, 0.0f), rtm::vector_set(5.0f, 0.5f, 5.0f), className);
      GetScene().Get<Collider>(floor).Layer = CollisionLayer::Static;
      return floor;
   }

   Entity AddSensor(const std::string& name, const rtm::vector4f position, const float halfExtent, const std::string& className) {
      const Entity sensor = AddBox(name, position, rtm::vector_set(halfExtent), className);
      Collider& collider = GetScene().Get<Collider>(sensor);
      collider.IsSensor = true;
      collider.Layer = CollisionLayer::Trigger;
      return sensor;
   }

   void Frame() {
      world.Update({}, FrameTime);
   }

   void Simulate(const float seconds) {
      for (float time = 0.0f; time < seconds; time += FrameTime) {
         Frame();
      }
   }
};


// The index of the first message equal to text, or the number of messages if there is none.
std::size_t
IndexOf(const std::vector<std::string>& messages, const std::string_view text) {
   return static_cast<std::size_t>(std::ranges::find(messages, text) - messages.begin());
}


bool
StartsWith(const std::vector<std::string>& messages, const std::string_view prefix) {
   return std::ranges::any_of(messages, [&](const std::string& message) {
      return message.starts_with(prefix);
   });
}

}


TEST_CASE("Scripts read and drive rigid bodies", "[Scripting][Physics]") {
   PhysicsScriptFixture fixture;
   const LogCapture capture;
   // A 1 m box of water, 1000 kg, floating with no gravity, so that only the script moves it.
   const Entity box = fixture.AddDynamicBox("Box", rtm::vector_set(0.0f, 5.0f, 0.0f), 0.5f, "Tests.BodyScript");
   fixture.GetScene().Get<RigidBody>(box).GravityScale = 0.0f;

   for (int frame = 0; frame < 6; ++frame) {
      fixture.Frame();
   }
   // Three frames of a force of mass * 1 m/s^2, one step each: 3 / 60 m/s.
   const rtm::vector4f velocity = fixture.GetPhysics().GetLinearVelocity(box);
   CHECK_THAT(rtm::vector_get_x(velocity), WithinAbs(3.0f * FrameTime, 1e-4f));
   CHECK_THAT(rtm::vector_get_z(velocity), WithinAbs(0.0f, 1e-4f));
   CHECK_THAT(rtm::vector_length3(fixture.GetPhysics().GetAngularVelocity(box)), WithinAbs(0.0f, 1e-4f));

   fixture.Frame();
   CHECK_THAT(capture.GetMessages("Body "), Equals(std::vector<std::string>{
                                               // The body is built by the first physics step, after the first OnUpdate.
                                               "Body 1 type=None",
                                               "Body 2 type=Dynamic mass=1000.00",
                                               "Body 2 linear=(1.00,2.00,3.00) angular=(0.00,1.00,0.00)",
                                               "Body 3 linear=(0.00,0.00,-2.00)",
                                               "Body 7 at=(10.00,1.00,0.00) linear=(0.00,0.00,0.00)",
                                            }));
}


TEST_CASE("Script queries hit the right entities, filtered by layer", "[Scripting][Physics]") {
   PhysicsScriptFixture fixture;
   const LogCapture capture;
   fixture.AddFloor();
   fixture.AddBox("Crate", rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(0.5f));
   fixture.AddBox("Asker", rtm::vector_set(0.0f, 3.0f, 0.0f), rtm::vector_set(0.25f), "Tests.QueryScript");

   fixture.Frame();
   fixture.Frame();
   CHECK_THAT(capture.GetMessages("Query "), Equals(std::vector<std::string>{
                                                // Static is layer 1 and Player layer 2, so together the mask is 2 + 4.
                                                "Query layers static=1 missing=-1 mask=6 unknown=0",
                                                // From 5 m up: the crate's top is 3.5 m below, the asker's 1.75 m, the floor's 5 m.
                                                "Query ignoring hit=Crate distance=3.50 normal=(0.00,1.00,0.00)",
                                                "Query all hit=Asker distance=1.75 normal=(0.00,1.00,0.00)",
                                                "Query static hit=Floor distance=5.00 normal=(0.00,1.00,0.00)",
                                                "Query player miss",
                                                // A 0.5 m sphere from x = 3 touches the crate's side at x = 0.5 after 2 m.
                                                "Query sphere hit=Crate distance=2.0 normal=(1.00,0.00,0.00)",
                                                "Query capsule hit=Crate distance=2.0 normalX=1.00",
                                                "Query overlap count=3 names=Asker,Crate,Floor",
                                                "Query overlap small count=3 written=True",
                                                "Query overlap static count=1 names=Floor",
                                             }));
   // A layer name the project lacks is reported, rather than silently matching nothing.
   CHECK(capture.Contains("no collision layer named 'Nope'"));
}


TEST_CASE("Sensor and contact events reach both entities' scripts, after OnUpdate", "[Scripting][Physics]") {
   PhysicsScriptFixture fixture;
   const LogCapture capture;
   fixture.AddFloor("Tests.EventScript");
   // A sensor between 1.5 m and 2.5 m up, and a box dropped through it onto the floor.
   fixture.AddSensor("Sensor", rtm::vector_set(0.0f, 2.0f, 0.0f), 0.5f, "Tests.OrderedEventScript");
   fixture.AddDynamicBox("Ball", rtm::vector_set(0.0f, 4.0f, 0.0f), 0.25f, "Tests.OrderedEventScript");

   const ScriptStatistics& statistics = fixture.scripts->GetStatistics();
   uint64_t mostCallsInAFrame = 0;
   uint32_t mostEvents = 0;
   for (float time = 0.0f; time < 2.0f; time += FrameTime) {
      const uint64_t calls = statistics.managedCallCount;
      fixture.Frame();
      mostCallsInAFrame = std::max(mostCallsInAFrame, statistics.managedCallCount - calls);
      mostEvents = std::max(mostEvents, statistics.physicsEventCount);
   }
   // However many events, a frame makes two calls into managed code at most: one to update, one
   // to deliver.
   CHECK(mostCallsInAFrame == 2);
   CHECK(mostEvents >= 2);

   const std::vector<std::string> messages = capture.GetMessages("Event ");
   const auto expectPair = [&](const std::string_view first, const std::string_view second) {
      const std::size_t index = IndexOf(messages, first);
      REQUIRE(index < messages.size());
      REQUIRE(index + 1 < messages.size());
      CHECK(messages[index + 1] == second);
      return index;
   };
   // Both sides are told, the sensor's script first, then the visitor's.
   const std::size_t enter = expectPair("Event Sensor SensorEnter Ball", "Event Ball SensorEnter Sensor");
   const std::size_t exit = expectPair("Event Sensor SensorExit Ball", "Event Ball SensorExit Sensor");
   CHECK(enter < exit);
   // Contacts go to both entities' scripts, the floor's included.
   const std::size_t begin = IndexOf(messages, "Event Ball ContactBegin Floor") < messages.size() ? IndexOf(messages, "Event Ball ContactBegin Floor") : IndexOf(messages, "Event Floor ContactBegin Ball");
   REQUIRE(begin < messages.size());
   CHECK(exit < begin);
   // A hard landing is a hit, its normal pointing from each script's entity to the other.
   CHECK(StartsWith(messages, "Event Ball ContactHit Floor fast=True normal=("));
   CHECK(std::ranges::any_of(messages, [](const std::string& message) {
      return message.starts_with("Event Ball ContactHit Floor") && message.find(",-1.00,") != std::string::npos;
   }));
   CHECK(std::ranges::any_of(messages, [](const std::string& message) {
      return message.starts_with("Event Floor ContactHit Ball") && message.find(",1.00,") != std::string::npos;
   }));

   // Events come after every OnUpdate of their frame, and before the next frame's.
   REQUIRE(enter >= 2);
   REQUIRE(enter + 3 < messages.size());
   const auto isUpdate = [&](const std::size_t index) {
      return messages[index].find(" OnUpdate ") != std::string::npos;
   };
   CHECK((isUpdate(enter - 1) && isUpdate(enter - 2)));
   CHECK((isUpdate(enter + 2) && isUpdate(enter + 3)));
}


TEST_CASE("Events about destroyed entities are not delivered", "[Scripting][Physics]") {
   PhysicsScriptFixture fixture;
   const LogCapture capture;
   fixture.AddSensor("Collector", rtm::vector_set(0.0f, 2.0f, 0.0f), 0.5f, "Tests.CollectorScript");
   const Entity ball = fixture.AddDynamicBox("Ball", rtm::vector_set(0.0f, 4.0f, 0.0f), 0.25f, "Tests.EventScript");

   fixture.Simulate(1.5f);
   const std::vector<std::string> messages = capture.GetMessages("Event ");
   // The collector destroys the ball as it enters. The destruction waits for the batch to end,
   // so the ball's own script still hears of the sensor it entered.
   CHECK_THAT(messages, Equals(std::vector<std::string>{"Event Collector collects Ball", "Event Ball SensorEnter Collector"}));
   CHECK_FALSE(fixture.GetScene().IsValid(ball));
   // Physics reports the ball leaving the sensor a step after it was destroyed, naming its stale
   // handle; that is not passed on, so no script is handed an entity that is gone, and nothing
   // logs a stale handle.
   CHECK_FALSE(capture.Contains("stale entity handle"));
}


TEST_CASE("A joint break reaches the scripts of both of its entities", "[Scripting][Physics]") {
   PhysicsScriptFixture fixture;
   const LogCapture capture;
   const Entity beam = fixture.AddBox("Beam", rtm::vector_set(0.0f, 6.0f, 0.0f), rtm::vector_set(1.0f, 0.25f, 0.25f), "Tests.EventScript");
   // 125 kg hung from the beam by a weld that holds 500 N: it breaks under the weight at once.
   const Entity weight = fixture.AddDynamicBox("Weight", rtm::vector_set(0.0f, 5.0f, 0.0f), 0.25f, "Tests.EventScript");
   fixture.GetScene().Add<FixedJoint>(weight, FixedJoint{.ConnectedBody = std::as_const(fixture.GetScene()).Get<Id>(beam), .BreakForce = 500.0f});

   fixture.Simulate(0.5f);
   CHECK_THAT(capture.GetMessages("JointBreak"), Equals(std::vector<std::string>{
                                                    "Event Weight JointBreak joint=Weight connected=Beam type=Fixed",
                                                    "Event Beam JointBreak joint=Weight connected=Beam type=Fixed",
                                                 }));
   CHECK(fixture.GetScene().Get<FixedJoint>(weight).IsBroken);
}


TEST_CASE("Scripts drive and mend joints", "[Scripting][Physics]") {
   PhysicsScriptFixture fixture;
   const LogCapture capture;
   // A 10 kg bar 1 m long, hinged to the world at its left end about Z.
   const Entity bar = fixture.AddDynamicBox("Bar", rtm::vector_set(0.0f, 5.0f, 0.0f), 0.5f, "Tests.HingeScript");
   fixture.GetScene().Get<Collider>(bar).HalfExtents = rtm::vector_set(0.5f, 0.05f, 0.05f);
   fixture.GetScene().Add<HingeJoint>(bar, HingeJoint{.Anchor = rtm::vector_set(-0.5f, 0.0f, 0.0f), .Axis = rtm::vector_set(0.0f, 0.0f, 1.0f)});

   fixture.Simulate(0.5f);
   const HingeJoint& hinge = fixture.GetScene().Get<HingeJoint>(bar);
   CHECK(hinge.IsMotorEnabled);
   CHECK(hinge.MotorSpeed == 2.0f);
   CHECK(hinge.MaxMotorTorque == 1000.0f);
   CHECK(hinge.TargetAngle == 0.25f);
   // The motor is far stronger than gravity on the bar, and turns it up at 2 rad/s.
   CHECK(hinge.CurrentAngle > 0.6f);
   // The angle the script reads in OnUpdate is the one the last physics step wrote back.
   const float angle = hinge.CurrentAngle;
   fixture.Frame();
   const std::vector<std::string> messages = capture.GetMessages("Hinge ");
   REQUIRE(messages.size() >= 3);
   CHECK(messages[0] == "Hinge exists=True slider=False motor=False torque=10.00");
   CHECK(messages[1] == "Hinge set motor=True speed=2.00 torque=1000.00 target=0.25");
   CHECK(messages.back() == std::format("Hinge angle={:.2f} broken=False", angle));

   // Broken (here by C++), and mended by the script setting IsBroken back to false.
   fixture.GetScene().Get<HingeJoint>(bar).IsBroken = true;
   fixture.Frame();
   CHECK(capture.Contains("Hinge mended"));
   fixture.Frame();
   CHECK_FALSE(fixture.GetScene().Get<HingeJoint>(bar).IsBroken);
   CHECK(fixture.GetPhysics().HasJoint(bar, JointType::Hinge));
}


TEST_CASE("Scripts move characters and make them jump", "[Scripting][Physics]") {
   PhysicsScriptFixture fixture;
   const LogCapture capture;
   fixture.AddFloor();
   const Entity character = fixture.GetScene().CreateEntity("Character");
   fixture.GetScene().Add<Script>(character, Script{.ClassName = "Tests.CharacterScript"});
   CharacterController controller;
   bool isDynamic = false;
   SECTION("Kinematic") {}
   SECTION("Dynamic") {
      controller.Movement = CharacterMovement::Dynamic;
      isDynamic = true;
   }
   fixture.GetScene().Add<CharacterController>(character, controller);

   for (int frame = 0; frame < 10; ++frame) {
      fixture.Frame();
   }
   CHECK_THAT(capture.GetMessages("Character "), Equals(std::vector<std::string>{
                                                    std::format("Character grounded=True hasGround=True normal=(0.00,1.00,0.00) dynamic={}", isDynamic ? "True" : "False"),
                                                    "Character jump=True again=False speed=4.00 grounded=False",
                                                 }));
   fixture.Simulate(0.25f);
   const rtm::vector4f position = fixture.GetScene().Get<Transform>(character).Translation;
   // Rising at 4 m/s, a quarter of a second after jumping.
   CHECK(rtm::vector_get_y(position) > 0.3f);
   // Moving along -Z at about 2 m/s (a dynamic character takes a moment to reach it).
   CHECK(rtm::vector_get_z(position) < -0.5f);
}


TEST_CASE("Scripts suspend characters, to move them where physics would not", "[Scripting][Physics]") {
   PhysicsScriptFixture fixture;
   const LogCapture capture;
   fixture.AddFloor();
   const Entity character = fixture.GetScene().CreateEntity("Character");
   fixture.GetScene().Add<Script>(character, Script{.ClassName = "Tests.SuspendCharacterScript"});
   CharacterController controller;
   SECTION("Kinematic") {}
   SECTION("Dynamic") {
      controller.Movement = CharacterMovement::Dynamic;
   }
   fixture.GetScene().Add<CharacterController>(character, controller);

   // Lifted a metre over ten frames, without gravity or the ground spring pulling it back.
   for (int frame = 0; frame < 11; ++frame) {
      fixture.Frame();
      if (frame < 10) {
         CHECK(fixture.GetPhysics().IsCharacterSuspended(character));
      }
   }
   CHECK_THAT(capture.GetMessages("Suspend "), Equals(std::vector<std::string>{
                                                  "Suspend suspended=True",
                                                  "Suspend height=1.00",
                                                  "Suspend suspended=False",
                                               }));
   CHECK_FALSE(fixture.GetPhysics().IsCharacterSuspended(character));

   // Put back, it falls to the floor again.
   fixture.Simulate(1.5f);
   CHECK(rtm::vector_get_y(fixture.GetScene().Get<Transform>(character).Translation) < 0.1f);
}


TEST_CASE("Scripts ask whether bodies and characters exist", "[Scripting][Physics]") {
   PhysicsScriptFixture fixture;
   const LogCapture capture;
   fixture.AddFloor();
   fixture.AddDynamicBox("Box", rtm::vector_set(0.0f, 2.0f, 0.0f), 0.5f, "Tests.ExistsScript");
   const Entity character = fixture.GetScene().CreateEntity("Character");
   fixture.GetScene().Add<CharacterController>(character);

   fixture.Frame();
   CHECK_THAT(capture.GetMessages("Exists "), Equals(std::vector<std::string>{
                                                 "Exists self body=True character=False hinge=False",
                                                 // A collider without a RigidBody is static: there is no RigidBody to drive.
                                                 "Exists floor body=False character=False",
                                                 "Exists character body=False character=True",
                                                 "Exists null body=False character=False",
                                              }));
   // Asking about a missing component does not report it missing.
   CHECK_FALSE(capture.Contains("which it does not have"));
}


TEST_CASE("Scripts list what is inside a sensor", "[Scripting][Physics]") {
   PhysicsScriptFixture fixture;
   const LogCapture capture;
   const Entity floor = fixture.AddFloor();
   // A 2 m sensor on the floor; two boxes dropped into it; a kinematic character standing in it,
   // which Box3D's sensors cannot see; and a static rock in it, which sensors do not report.
   const Entity zone = fixture.AddSensor("Zone", rtm::vector_set(0.0f, 1.0f, 0.0f), 1.0f, "Tests.SensorWatchScript");
   const Entity boxA = fixture.AddDynamicBox("Box A", rtm::vector_set(-0.5f, 1.5f, 0.0f), 0.2f);
   fixture.AddDynamicBox("Box B", rtm::vector_set(0.5f, 1.5f, 0.0f), 0.2f);
   fixture.AddBox("Rock", rtm::vector_set(0.0f, 0.2f, 0.5f), rtm::vector_set(0.2f));
   const Entity character = fixture.GetScene().CreateEntity("Character");
   fixture.GetScene().Get<Transform>(character).Translation = rtm::vector_set(0.0f, 0.0f, -0.7f);
   fixture.GetScene().Add<CharacterController>(character, CharacterController{.Radius = 0.3f, .Height = 1.5f});

   fixture.Simulate(0.5f);
   // The same for C++ gameplay, from the physics world.
   std::vector<Entity> inside;
   fixture.GetPhysics().GetSensorOverlaps(zone, inside);
   CHECK(inside.size() == 3);
   fixture.GetPhysics().GetSensorOverlaps(floor, inside);
   CHECK(inside.empty());

   // A visitor destroyed is gone from the list at once, before the step that ends its overlap.
   fixture.GetScene().DestroyEntity(boxA);
   fixture.Frame();
   fixture.Frame();

   const std::vector<std::string> messages = capture.GetMessages("Inside ");
   REQUIRE(messages.size() >= 4);
   // Before the first step, nothing; then everything, however many frames each took to arrive.
   CHECK(messages.front() == "Inside count=0 names=");
   CHECK(std::ranges::contains(messages, "Inside count=3 names=Box A,Box B,Character"));
   CHECK(std::ranges::contains(messages, "Inside small=3 floor=0"));
   CHECK(messages[messages.size() - 2] == "Inside count=2 names=Box B,Character");
   CHECK(messages.back() == "Inside small=2 floor=0");
}


TEST_CASE("An exception in an event handler disables only that script", "[Scripting][Physics]") {
   PhysicsScriptFixture fixture;
   const LogCapture capture;
   fixture.AddFloor("Tests.EventScript");
   fixture.AddDynamicBox("Ball", rtm::vector_set(0.0f, 1.0f, 0.0f), 0.25f, "Tests.ThrowingEventScript");

   fixture.Simulate(1.0f);
   CHECK(capture.Contains("Script Tests.ThrowingEventScript on entity 'Ball' threw in OnContactBegin, and has been disabled"));
   // The floor's script heard of the same contact, after the ball's threw.
   CHECK(!capture.GetMessages("Event Floor ContactBegin Ball").empty());
   const std::size_t updates = capture.GetMessages("ThrowingEvent Ball update").size();
   fixture.Simulate(0.5f);
   CHECK(capture.GetMessages("ThrowingEvent Ball update").size() == updates);
   CHECK(capture.GetMessages("Event Floor ContactEnd Ball").empty());
}


TEST_CASE("Scripts find a ragdoll's bones, push the bone a ray hit, and set off blasts", "[Scripting][Physics][Ragdoll]") {
   PhysicsScriptFixture fixture;
   const LogCapture capture;
   // A character of three joints, two with bodies (Hips and Spine), high in the air.
   const AssetId skeletonId{.High = 9, .Low = 1};
   const AssetId ragdollId{.High = 9, .Low = 2};
   std::vector<rtm::vqvf> restPose = {
      rtm::vqv_set(rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0f)),
      rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(1.0f)),
      rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0f, 0.2f, 0.0f), rtm::vector_set(1.0f)),
   };
   fixture.assets.Add(skeletonId, SkeletonAsset{.name = "Character", .skeleton = Skeleton({"Root", "Hips", "Spine"}, {NoParent, 0, 1}, std::move(restPose))});
   RagdollDefinition definition;
   const RagdollShape capsule{.type = RagdollShapeType::Capsule, .center = {0.0f, 0.1f, 0.0f}, .axis = {1.0f, 0.0f, 0.0f}, .radius = 0.12f, .halfLength = 0.1f};
   definition.bones = {
      RagdollBone{.joint = "Hips", .shape = capsule},
      RagdollBone{.joint = "Spine", .parent = "Hips", .shape = capsule, .constraint = {.type = RagdollJointType::Ball, .axis = {0.0f, 1.0f, 0.0f}, .coneAngle = 0.5f}},
   };
   fixture.assets.Add(ragdollId, RagdollAsset{.name = "Character Ragdoll", .skeleton = skeletonId, .ragdoll = definition});

   Scene& scene = fixture.GetScene();
   const Entity character = scene.CreateEntity("Character");
   scene.Get<Transform>(character).Translation = rtm::vector_set(0.0f, 5.0f, 0.0f);
   scene.Add<Animator>(character);
   scene.Add<SkeletonPose>(character, SkeletonPose{.Skeleton = skeletonId});
   scene.Add<Ragdoll>(character, Ragdoll{.Asset = ragdollId});
   scene.Add<Script>(character, Script{.ClassName = "Tests.RagdollScript"});

   for (int frame = 0; frame < 5; ++frame) {
      fixture.Frame();
   }
   CHECK_THAT(capture.GetMessages("Ragdoll "), Equals(std::vector<std::string>{
                                                  "Ragdoll count=2 spine=1 missing=-1 name=Spine none=null",
                                                  // The ray from above meets the spine first, and names the character.
                                                  "Ragdoll hit=Character bone=1 name=Spine",
                                                  "Ragdoll posed=True high=True facing=True",
                                               }));
   // Pushed in the frame it was made to fall, before its bodies were dynamic.
   CHECK(fixture.GetScene().Get<Ragdoll>(character).Mode == RagdollMode::Falling);
   CHECK(rtm::vector_get_z(fixture.GetPhysics().GetRagdollLinearVelocity(character, 1)) > 0.1f);

   // Another, started at a speed of its script's choosing.
   const Entity moving = scene.CreateEntity("Moving");
   scene.Get<Transform>(moving).Translation = rtm::vector_set(-20.0f, 5.0f, 0.0f);
   scene.Add<Animator>(moving);
   scene.Add<SkeletonPose>(moving, SkeletonPose{.Skeleton = skeletonId});
   scene.Add<Ragdoll>(moving, Ragdoll{.Asset = ragdollId});
   scene.Add<Script>(moving, Script{.ClassName = "Tests.MovingRagdollScript"});
   for (int frame = 0; frame < 3; ++frame) {
      fixture.Frame();
   }
   CHECK_THAT(capture.GetMessages("Moving short"), Equals(std::vector<std::string>{"Moving short=False timeless=False started=True falling=True"}));
   CHECK_THAT(rtm::vector_get_z(fixture.GetPhysics().GetRagdollLinearVelocity(moving, 0)), WithinAbs(5.0f, 0.1f));

   // A blast from a box's -X side throws it along +X, out of reach of the character.
   const Entity box = fixture.AddDynamicBox("Box", rtm::vector_set(20.0f, 5.0f, 0.0f), 0.25f, "Tests.BlastScript");
   fixture.GetScene().Get<RigidBody>(box).GravityScale = 0.0f;
   fixture.Frame();
   fixture.Frame();
   CHECK(rtm::vector_get_x(fixture.GetPhysics().GetLinearVelocity(box)) > 1.0f);
}
