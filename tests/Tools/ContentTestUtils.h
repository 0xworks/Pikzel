#pragma once

#include "Pikzel/Core/Guid.h"
#include "Pikzel/Core/Id.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scripting/ScriptSystem.h"
#include "PikzelContent/ContentLookup.h"

#include <optional>
#include <span>
#include <vector>

// A made-up project for testing PikzelContent: a few assets, a script class and a prefab.
struct ContentFixture {
   ContentFixture() {
      Pikzel::RegisterSceneComponents(components);
      Pikzel::RegisterScriptComponents(components);

      Pikzel::ScriptClassDescription player{.name = "Game.Player"};
      player.fields.push_back({.name = "Speed", .type = Pikzel::ScriptFieldType::Float});
      player.fields.push_back({.name = "Precise", .type = Pikzel::ScriptFieldType::Double, .defaultValue = Pikzel::MakeDefaultScriptFieldValue(Pikzel::ScriptFieldType::Double)});
      player.fields.push_back({.name = "Target", .type = Pikzel::ScriptFieldType::Entity, .defaultValue = Pikzel::MakeDefaultScriptFieldValue(Pikzel::ScriptFieldType::Entity)});
      player.fields.push_back({.name = "Offset", .type = Pikzel::ScriptFieldType::Vector3, .defaultValue = Pikzel::MakeDefaultScriptFieldValue(Pikzel::ScriptFieldType::Vector3)});
      player.fields.push_back({.name = "Mode", .type = Pikzel::ScriptFieldType::Enum, .defaultValue = Pikzel::MakeDefaultScriptFieldValue(Pikzel::ScriptFieldType::Enum), .enumValues = {"Walk", "Run"}});
      player.fields.push_back({.name = "Skins", .type = Pikzel::ScriptFieldType::Material, .isList = true, .defaultValue = {.type = Pikzel::ScriptFieldType::Material, .isList = true, .items = {}}});
      player.fields.push_back({.name = "Friends", .type = Pikzel::ScriptFieldType::Entity, .isList = true, .defaultValue = {.type = Pikzel::ScriptFieldType::Entity, .isList = true, .items = {}}});
      player.fields.push_back({.name = "Words", .type = Pikzel::ScriptFieldType::String, .isList = true, .defaultValue = {.type = Pikzel::ScriptFieldType::String, .isList = true, .items = {}}});
      scriptClasses.emplace();
      scriptClasses->push_back(std::move(player));
   }

   static constexpr Pikzel::Guid CrateModel{1, 1};
   static constexpr Pikzel::Guid CrateMesh{1, 2};
   static constexpr Pikzel::Guid WoodMaterial{1, 3};
   static constexpr Pikzel::Guid RobotModel{2, 1};
   static constexpr Pikzel::Guid RobotHead{2, 2};
   static constexpr Pikzel::Guid RobotBody{2, 3};
   static constexpr Pikzel::Guid Box{3, 1};
   static constexpr Pikzel::Guid Prefab{4, 1};
   static constexpr Pikzel::Guid Walk{5, 1};
   static constexpr Pikzel::Guid Bricks{6, 1};

   Pikzel::ComponentRegistry components;
   std::vector<Pikzel::ContentAsset> assets = {
      {.id = CrateModel, .type = Pikzel::AssetType::Model, .source = "Models/Crate.glb", .name = "Crate", .isMain = true},
      {.id = CrateMesh, .type = Pikzel::AssetType::Mesh, .source = "Models/Crate.glb", .name = "Crate"},
      {.id = WoodMaterial, .type = Pikzel::AssetType::Material, .source = "Models/Crate.glb", .name = "Wood"},
      {.id = RobotModel, .type = Pikzel::AssetType::Model, .source = "Models/Robot.glb", .name = "Robot", .isMain = true},
      {.id = RobotHead, .type = Pikzel::AssetType::Mesh, .source = "Models/Robot.glb", .name = "Head"},
      {.id = RobotBody, .type = Pikzel::AssetType::Mesh, .source = "Models/Robot.glb", .name = "Body"},
      {.id = Box, .type = Pikzel::AssetType::Mesh, .name = "Box", .isMain = true},
      {.id = Prefab, .type = Pikzel::AssetType::Prefab, .source = "Lamp.pkprefab", .name = "Lamp", .isMain = true},
      {.id = Walk, .type = Pikzel::AssetType::Clip, .source = "Walk.glb", .name = "Walk"},
      {.id = Bricks, .type = Pikzel::AssetType::Texture, .source = "Bricks.png", .name = "Bricks", .isMain = true},
   };
   // Nothing for scripts that are not built.
   std::optional<std::vector<Pikzel::ScriptClassDescription>> scriptClasses;
   Pikzel::Scene prefab;
   Pikzel::ContentLookup lookup = {
      .getAssets = [this]() -> std::span<const Pikzel::ContentAsset> {
         return assets;
      },
      .getScriptClasses = [this]() -> const std::vector<Pikzel::ScriptClassDescription>* {
         return scriptClasses ? &*scriptClasses : nullptr;
      },
      .findPrefab = [this](const Pikzel::AssetId id) -> const Pikzel::Scene* {
         return id == Prefab ? &prefab : nullptr;
      },
   };
};
