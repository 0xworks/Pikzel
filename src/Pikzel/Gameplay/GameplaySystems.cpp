#include "Pikzel/Gameplay/GameplaySystems.h"
#include "Pikzel/Gameplay/PlayerCharacter.h"
#include "Pikzel/Gameplay/ThirdPersonCamera.h"
#include "Pikzel/Gameplay/Triggers.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/World.h"

#include <array>
#include <cstdint>
#include <memory>

namespace Pikzel {

namespace {

constexpr std::array s_SpeedSourceValues = {
   EnumValue{"Requested", static_cast<int64_t>(SpeedSource::Requested)},
   EnumValue{"Measured", static_cast<int64_t>(SpeedSource::Measured)},
};

}


void
RegisterGameplayComponents(ComponentRegistry& registry) {
   // Runtime state (the character's current speed, the camera's orbit) is not registered, so it
   // is neither saved nor shown.

   registry.Register<PlayerCharacter>("PlayerCharacter")
      .Field<&PlayerCharacter::MoveAction>("moveAction")
      .Field<&PlayerCharacter::SprintAction>("sprintAction")
      .Field<&PlayerCharacter::JumpAction>("jumpAction")
      .Field<&PlayerCharacter::SpeedInput>("speedInput")
      .Field<&PlayerCharacter::SpeedInputSource>("speedInputSource", {.enumValues = s_SpeedSourceValues})
      .Field<&PlayerCharacter::JumpTrigger>("jumpTrigger")
      .Field<&PlayerCharacter::WalkSpeed>("walkSpeed", {.min = 0.0f, .max = 100.0f, .speed = 0.05f, .unit = "m/s"})
      .Field<&PlayerCharacter::RunSpeed>("runSpeed", {.min = 0.0f, .max = 100.0f, .speed = 0.05f, .unit = "m/s"})
      .Field<&PlayerCharacter::Acceleration>("acceleration", {.min = 0.0f, .max = 1000.0f, .speed = 0.1f, .unit = "m/s\xC2\xB2"})
      .Field<&PlayerCharacter::TurnRate>("turnRate", {.label = "Turn Rate (\xC2\xB0/s)", .hint = FieldHint::Angle, .min = 0.0f, .max = 100.0f})
      .Field<&PlayerCharacter::JumpSpeed>("jumpSpeed", {.min = 0.0f, .max = 100.0f, .speed = 0.05f, .unit = "m/s"});

   registry.Register<ThirdPersonCamera>("ThirdPersonCamera")
      .Field<&ThirdPersonCamera::Target>("target", {.hint = FieldHint::Entity})
      .Field<&ThirdPersonCamera::Distance>("distance", {.min = 0.0f, .max = 1000.0f, .speed = 0.05f, .unit = "m"})
      .Field<&ThirdPersonCamera::Height>("height", {.min = -100.0f, .max = 100.0f, .speed = 0.05f, .unit = "m"})
      .Field<&ThirdPersonCamera::MinPitch>("minPitch", {.hint = FieldHint::Angle, .min = -1.5f, .max = 1.5f})
      .Field<&ThirdPersonCamera::MaxPitch>("maxPitch", {.hint = FieldHint::Angle, .min = -1.5f, .max = 1.5f})
      .Field<&ThirdPersonCamera::LookAction>("lookAction")
      .Field<&ThirdPersonCamera::IsPitchInverted>("isPitchInverted", {.label = "Invert Pitch"})
      .Field<&ThirdPersonCamera::ProbeRadius>("probeRadius", {.min = 0.0f, .max = 2.0f, .speed = 0.01f, .unit = "m"})
      .Field<&ThirdPersonCamera::ArmReturnTime>("armReturnTime", {.min = 0.0f, .max = 5.0f, .speed = 0.01f, .unit = "s"})
      .Field<&ThirdPersonCamera::FollowTime>("followTime", {.min = 0.0f, .max = 5.0f, .speed = 0.01f, .unit = "s"})
      .Field<&ThirdPersonCamera::VerticalFollowTime>("verticalFollowTime", {.min = 0.0f, .max = 5.0f, .speed = 0.01f, .unit = "s"});

   registry.Register<Pickup>("Pickup")
      .Field<&Pickup::Value>("value");

   registry.Register<KillZone>("KillZone")
      .Field<&KillZone::Respawn>("respawn", {.hint = FieldHint::Entity});
}


void
AddGameplaySystems(World& world) {
   world.AddGameplaySystem(std::make_unique<PlayerCharacterSystem>());
   world.AddGameplaySystem(std::make_unique<ThirdPersonCameraSystem>());
   world.AddGameplaySystem(std::make_unique<TriggerSystem>());
}

}
