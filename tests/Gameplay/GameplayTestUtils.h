#pragma once

#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Gameplay/GameplaySystems.h"
#include "Pikzel/Input/InputMap.h"
#include "Pikzel/Input/InputState.h"
#include "Pikzel/Scene/World.h"

#include "TemporaryDirectory.h"

#include <cstddef>
#include <initializer_list>
#include <vector>

// A world running the engine's gameplay systems, with the actions they read by default, bound to
// the keyboard and mouse. Scenes without models need no compiled assets.
struct GameplayFixture {
   static constexpr float LookScale = 0.0025f;

   static std::vector<Pikzel::InputAction> MakeActions() {
      using namespace Pikzel;
      return {
         {.name = "Move", .type = InputActionType::Axis2D, .deadZone = 0.0f, .bindings = {
                                                                                {.source = Key::W, .component = InputAxisComponent::Y},
                                                                                {.source = Key::S, .scale = -1.0f, .component = InputAxisComponent::Y},
                                                                                {.source = Key::D, .component = InputAxisComponent::X},
                                                                                {.source = Key::A, .scale = -1.0f, .component = InputAxisComponent::X},
                                                                             }},
         {.name = "Look", .type = InputActionType::Delta2D, .deadZone = 0.0f, .bindings = {
                                                                                 {.source = MouseAxis::MoveX, .scale = LookScale, .component = InputAxisComponent::X},
                                                                                 {.source = MouseAxis::MoveY, .scale = LookScale, .component = InputAxisComponent::Y},
                                                                              }},
         {.name = "Sprint", .bindings = {{.source = Key::LeftShift}}},
         {.name = "Jump", .bindings = {{.source = Key::Space}}},
      };
   }

   TemporaryDirectory directory{"GameplayTests"};
   Pikzel::JobPool backgroundJobs{{.name = "Background worker", .threadCount = 2}};
   Pikzel::AssetManager assets{{.directory = directory.GetPath()}, backgroundJobs};
   Pikzel::JobPool jobs;
   Pikzel::World world{assets, jobs, MakeActions()};

   GameplayFixture() {
      Pikzel::AddGameplaySystems(world);
   }
};


inline Pikzel::InputFrame WithKeysDown(std::initializer_list<Pikzel::Key> keys) {
   Pikzel::InputFrame frame;
   for (const Pikzel::Key key : keys) {
      frame.keysDown[static_cast<size_t>(key)] = true;
   }
   return frame;
}


inline Pikzel::InputFrame WithCursorAt(const double x, const double y) {
   Pikzel::InputFrame frame;
   frame.cursorPosition = {.x = x, .y = y};
   return frame;
}
