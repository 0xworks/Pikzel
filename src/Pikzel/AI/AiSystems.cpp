#include "Pikzel/AI/AiSystems.h"
#include "Pikzel/AI/Sight.h"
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
}


void
AddAiSystems(World& world) {
   world.AddGameplaySystem(std::make_unique<SightSystem>());
}

}
