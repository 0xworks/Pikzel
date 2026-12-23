#include "Pikzel/AI/AiSystems.h"
#include "Pikzel/AI/Sight.h"
#include "Pikzel/AI/SteeringAgent.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/World.h"

#include <memory>
#include <numbers>

namespace Pikzel {

void
RegisterAiComponents(ComponentRegistry& registry) {
   // The readings are fields so that scripts and the properties panel can read them. They are
   // worked out each frame, so they are neither saved nor edited.
   registry.Register<Sight>("Sight")
      .Field<&Sight::Target>("target", {.hint = FieldHint::Entity})
      .Field<&Sight::Range>("range", {.min = 0.0f, .max = 1000.0f, .speed = 0.1f, .unit = "m"})
      .Field<&Sight::ConeAngle>("coneAngle", {.tooltip = "How wide it sees, from one side of the cone to the other. 360 sees all round.", .hint = FieldHint::Angle, .min = 0.0f, .max = 2.0f * std::numbers::pi_v<float>})
      .Field<&Sight::IsTargetVisible>("isTargetVisible", {.label = "Target Visible", .isSaved = false, .isEditable = false})
      .Field<&Sight::VisibleShare>("visibleShare", {.isSaved = false, .isEditable = false})
      .Vector3Field<&Sight::LastSeenPosition>("lastSeenPosition", {.unit = "m", .isSaved = false, .isEditable = false})
      .Vector3Field<&Sight::LastSeenVelocity>("lastSeenVelocity", {.unit = "m/s", .isSaved = false, .isEditable = false})
      .Field<&Sight::TimeSinceSeen>("timeSinceSeen", {.tooltip = "Seconds since the target was last seen. Negative if it never has been.", .unit = "s", .isSaved = false, .isEditable = false});

   registry.Register<SteeringAgent>("SteeringAgent")
      .Field<&SteeringAgent::MaxSpeed>("maxSpeed", {.min = 0.0f, .max = 100.0f, .speed = 0.05f, .unit = "m/s"})
      .Field<&SteeringAgent::MaxAcceleration>("maxAcceleration", {.min = 0.0f, .max = 1000.0f, .speed = 0.1f, .unit = "m/s\xC2\xB2"})
      .Field<&SteeringAgent::ArriveDistance>("arriveDistance", {.tooltip = "How far from the goal it starts to ease off.", .min = 0.0f, .max = 100.0f, .speed = 0.05f, .unit = "m"})
      .Field<&SteeringAgent::Radius>("radius", {.tooltip = "The size of the sphere it flies as.", .min = 0.01f, .max = 10.0f, .speed = 0.01f, .unit = "m"})
      .Field<&SteeringAgent::AvoidTime>("avoidTime", {.tooltip = "How far ahead it looks for something in its way.", .min = 0.0f, .max = 5.0f, .speed = 0.01f, .unit = "s"})
      .Field<&SteeringAgent::IsAvoiding>("isAvoiding", {.label = "Avoiding", .tooltip = "Whether it finds a way round what is in its way. Off, it goes straight, and is stopped."})
      .Field<&SteeringAgent::HasGoal>("hasGoal", {.isSaved = false})
      .Vector3Field<&SteeringAgent::Goal>("goal", {.unit = "m", .isSaved = false})
      .Vector3Field<&SteeringAgent::GoalVelocity>("goalVelocity", {.unit = "m/s", .isSaved = false})
      .Vector3Field<&SteeringAgent::Velocity>("velocity", {.unit = "m/s", .isSaved = false})
      .Field<&SteeringAgent::IsBlocked>("isBlocked", {.label = "Blocked", .isSaved = false, .isEditable = false});
}


void
AddAiSystems(World& world) {
   world.AddGameplaySystem(std::make_unique<SteeringSystem>());
   world.AddGameplaySystem(std::make_unique<SightSystem>());
}

}
