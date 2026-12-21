#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Asset/ProjectSettings.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Game/GameSession.h"
#include "Pikzel/Input/InputState.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "Pikzel/Scripting/ScriptSystem.h"

#include "Scripting/ScriptTestUtils.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <format>
#include <stdexcept>
#include <string>

namespace pk = Pikzel;

namespace {

const pk::AssetId s_SceneId = {.High = 0x5ce4e, .Low = 1};

std::filesystem::path
GetTestScriptsPath() {
   return pk::Filesystem::GetExecutableDirectory() / "TestScripts" / "TestScripts.dll";
}


// Compiles a scene of one entity, Cube, running the script class className, into directory, as
// the asset compiler would: a scene asset holding the scene file's text.
// fields is the script's fields as a scene file writes them, a JSON object.
void
WriteCubeScene(const std::filesystem::path& directory, const pk::ComponentRegistry& components, const std::string& className, const std::string& fields = {}) {
   pk::Scene scene;
   const pk::Entity cube = scene.CreateEntity("Cube");
   scene.Add<pk::Script>(cube, pk::Script{.ClassName = className, .Fields = fields});
   pk::WriteAssetFile(directory, s_SceneId, pk::SceneAsset{.name = "Level", .text = pk::SerializeScene(scene, components, {})});
}

}


TEST_CASE("A game session plays a compiled scene, with its scripts", "[game][scripting]") {
   const TemporaryDirectory directory("GameSessionPlays");
   pk::JobPool frameJobs({.name = "Frame worker", .threadCount = 1});
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 1});
   pk::AssetManager assets({.directory = directory.GetPath()}, backgroundJobs);
   const LogCapture log;

   pk::GameSession session(assets, frameJobs, pk::ProjectSettings{}, GetTestScriptsPath());
   WriteCubeScene(directory.GetPath(), session.GetComponents(), "Tests.LifecycleScript");
   session.LoadScene(s_SceneId);

   pk::World& world = session.GetWorld();
   CHECK(world.IsSimulating());
   CHECK(world.GetScene().GetEntityCount() == 1);

   world.Update({}, 1.0f / 60.0f);
   CHECK(log.Contains("Lifecycle Cube OnCreate"));
   CHECK(log.Contains("Lifecycle Cube OnUpdate"));
}


TEST_CASE("A game session without scripts plays a scene whose scripts are left unrun", "[game][scripting]") {
   const TemporaryDirectory directory("GameSessionNoScripts");
   pk::JobPool frameJobs({.name = "Frame worker", .threadCount = 1});
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 1});
   pk::AssetManager assets({.directory = directory.GetPath()}, backgroundJobs);
   const LogCapture log;

   pk::GameSession session(assets, frameJobs, pk::ProjectSettings{}, {});
   WriteCubeScene(directory.GetPath(), session.GetComponents(), "Tests.LifecycleScript");
   session.LoadScene(s_SceneId);
   session.GetWorld().Update({}, 1.0f / 60.0f);

   CHECK(session.GetWorld().GetScene().GetEntityCount() == 1);
   CHECK_FALSE(log.Contains("Lifecycle Cube OnCreate"));
}


TEST_CASE("A game session fails to start without its scripts, and fails to load a scene not compiled", "[game][scripting]") {
   const TemporaryDirectory directory("GameSessionFails");
   pk::JobPool frameJobs({.name = "Frame worker", .threadCount = 1});
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 1});
   pk::AssetManager assets({.directory = directory.GetPath()}, backgroundJobs);

   CHECK_THROWS_AS(pk::GameSession(assets, frameJobs, pk::ProjectSettings{}, GetTestScriptsPath().parent_path() / "Missing.dll"), std::runtime_error);

   pk::GameSession session(assets, frameJobs, pk::ProjectSettings{}, {});
   CHECK_THROWS(session.LoadScene(s_SceneId));
}


TEST_CASE("A game's script can end it", "[game][scripting]") {
   const TemporaryDirectory directory("GameSessionQuit");
   pk::JobPool frameJobs({.name = "Frame worker", .threadCount = 1});
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 1});
   pk::AssetManager assets({.directory = directory.GetPath()}, backgroundJobs);

   pk::GameSession session(assets, frameJobs, pk::ProjectSettings{}, GetTestScriptsPath());
   WriteCubeScene(directory.GetPath(), session.GetComponents(), "Tests.QuitScript");
   session.LoadScene(s_SceneId);
   pk::World& world = session.GetWorld();

   world.Update({}, 1.0f / 60.0f);
   CHECK_FALSE(world.IsQuitRequested());
   world.Update({}, 1.0f / 60.0f);
   CHECK(world.IsQuitRequested());
}


TEST_CASE("A game's script can change the render quality, which its program follows", "[game][scripting]") {
   const TemporaryDirectory directory("GameSessionQuality");
   pk::JobPool frameJobs({.name = "Frame worker", .threadCount = 1});
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 1});
   pk::AssetManager assets({.directory = directory.GetPath()}, backgroundJobs);
   const LogCapture log;

   pk::GameSession session(assets, frameJobs, pk::ProjectSettings{}, GetTestScriptsPath());
   WriteCubeScene(directory.GetPath(), session.GetComponents(), "Tests.QualityScript");
   session.LoadScene(s_SceneId);
   pk::World& world = session.GetWorld();

   // The script starts from what the program set.
   world.SetRenderQuality(pk::RenderQuality::Medium);
   world.Update({}, 1.0f / 60.0f);
   CHECK(world.GetRenderQuality() == pk::RenderQuality::Low);
   // There is nothing below Low, so the change is refused.
   world.Update({}, 1.0f / 60.0f);
   CHECK(world.GetRenderQuality() == pk::RenderQuality::Low);
   CHECK(log.GetMessages("Quality ") == std::vector<std::string>{"Quality Medium to Low", "Quality Low to Low"});

   // It is runtime state, like the rest of what gameplay asks of the program.
   world.SetSimulating(false);
   CHECK(world.GetRenderQuality() == pk::RenderQuality::High);
}


TEST_CASE("A game's script can change scene, which its program loads after the frame", "[game][scripting]") {
   const TemporaryDirectory directory("GameSessionSceneLoad");
   pk::JobPool frameJobs({.name = "Frame worker", .threadCount = 1});
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 1});
   pk::AssetManager assets({.directory = directory.GetPath()}, backgroundJobs);
   const LogCapture log;

   pk::GameSession session(assets, frameJobs, pk::ProjectSettings{}, GetTestScriptsPath());
   const pk::AssetId nextId = {.High = 0x5ce4e, .Low = 2};
   pk::Scene next;
   next.CreateEntity("Sphere");
   next.CreateEntity("Plane");
   pk::WriteAssetFile(directory.GetPath(), nextId, pk::SceneAsset{.name = "Next", .text = pk::SerializeScene(next, session.GetComponents(), {})});

   SECTION("The scene its field names") {
      WriteCubeScene(directory.GetPath(), session.GetComponents(), "Tests.SceneLoadScript", std::format(R"({{"Next":{{"type":"Scene","value":"{}"}}}})", nextId));
      session.LoadScene(s_SceneId);
      pk::World& world = session.GetWorld();

      world.Update({}, 1.0f / 60.0f);
      CHECK(world.GetRequestedScene().IsNull());
      world.Update({}, 1.0f / 60.0f);
      CHECK(world.GetRequestedScene() == nextId);
      // The world only remembers the request: the scene is the same until the program loads the
      // one asked for, which forgets it.
      CHECK(world.GetScene().GetEntityCount() == 1);
      session.LoadScene(world.GetRequestedScene());
      CHECK(world.GetRequestedScene().IsNull());
      CHECK(world.GetScene().GetEntityCount() == 2);
   }

   SECTION("Not a field left unset") {
      WriteCubeScene(directory.GetPath(), session.GetComponents(), "Tests.SceneLoadScript");
      session.LoadScene(s_SceneId);
      pk::World& world = session.GetWorld();
      world.Update({}, 1.0f / 60.0f);
      world.Update({}, 1.0f / 60.0f);
      CHECK(world.GetRequestedScene().IsNull());
      CHECK(log.Contains("names no scene"));
   }
}
