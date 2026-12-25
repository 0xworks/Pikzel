#include "PikzelAssetPipeline/AssetDatabase.h"
#include "Pikzel/Asset/ProjectSettings.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>

namespace pk = Pikzel;

namespace {

void
WriteText(const std::filesystem::path& path, const std::string_view text) {
   std::filesystem::create_directories(path.parent_path());
   std::ofstream(path, std::ios::binary) << text;
}


std::string
ReadText(const std::filesystem::path& path) {
   std::ifstream file(path, std::ios::binary);
   return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

}


TEST_CASE("A project without a settings file gets the defaults", "[asset][project]") {
   const TemporaryDirectory directory("ProjectSettingsMissing");
   const pk::ProjectSettings settings = pk::LoadProjectSettings(directory.GetPath());
   CHECK(settings.startupScene.IsNull());
}


TEST_CASE("The startup scene is saved by id and read back", "[asset][project]") {
   const TemporaryDirectory directory("ProjectSettingsRoundTrip");
   const pk::AssetId scene = {.High = 0x9d41c7a0e2b34f6a, .Low = 0x8c15d3e07b92a6f1};
   pk::SaveProjectSettings(directory.GetPath(), {.startupScene = scene});

   const std::string text = ReadText(directory.GetPath() / pk::ProjectSettingsFileName);
   CHECK(text.contains(R"("version": 2)"));
   CHECK(text.contains(R"("startupScene": "9d41c7a0e2b34f6a8c15d3e07b92a6f1")"));

   const pk::ProjectSettings settings = pk::LoadProjectSettings(directory.GetPath());
   CHECK(settings.startupScene == scene);
   CHECK(settings.formerStartupScene.empty());

   pk::SaveProjectSettings(directory.GetPath(), {});
   CHECK_FALSE(ReadText(directory.GetPath() / pk::ProjectSettingsFileName).contains("startupScene"));
   CHECK(pk::LoadProjectSettings(directory.GetPath()).startupScene.IsNull());
}


TEST_CASE("A version 1 file's startup scene path is kept for the editor to look up", "[asset][project]") {
   const TemporaryDirectory directory("ProjectSettingsVersion1");
   const std::filesystem::path file = directory.GetPath() / pk::ProjectSettingsFileName;
   WriteText(file, R"({"format": "Pikzel Project", "version": 1, "startupScene": "Scenes/Main.pkscene"})");

   const pk::ProjectSettings settings = pk::LoadProjectSettings(directory.GetPath());
   CHECK(settings.startupScene.IsNull());
   CHECK(settings.formerStartupScene == (std::filesystem::path("Scenes") / "Main.pkscene"));

   WriteText(file, R"({"format": "Pikzel Project", "version": 2, "startupScene": "Scenes/Main.pkscene"})");
   CHECK_THROWS(pk::LoadProjectSettings(directory.GetPath()));
}


TEST_CASE("Collision layers are saved by name, and left out while they are the defaults", "[asset][project]") {
   const TemporaryDirectory directory("ProjectSettingsLayers");
   pk::SaveProjectSettings(directory.GetPath(), {});
   CHECK_FALSE(ReadText(directory.GetPath() / pk::ProjectSettingsFileName).contains("collisionLayers"));
   CHECK(pk::LoadProjectSettings(directory.GetPath()).collisionLayers == pk::CollisionLayers::MakeDefault());

   pk::ProjectSettings settings;
   settings.collisionLayers.AddLayer("Water");
   settings.collisionLayers.SetCollides(pk::CollisionLayer::Player, pk::CollisionLayer::Default, false);
   settings.collisionLayers.SetCollides(6, 6, false);
   pk::SaveProjectSettings(directory.GetPath(), settings);
   CHECK(ReadText(directory.GetPath() / pk::ProjectSettingsFileName).contains(R"("name": "Water")"));

   const pk::ProjectSettings loaded = pk::LoadProjectSettings(directory.GetPath());
   CHECK(loaded.collisionLayers == settings.collisionLayers);
   CHECK_FALSE(loaded.collisionLayers.DoCollide(pk::CollisionLayer::Default, pk::CollisionLayer::Player));
}


TEST_CASE("Collision layers listed one way collide both ways, and unknown names are errors", "[asset][project]") {
   const TemporaryDirectory directory("ProjectSettingsLayerNames");
   const std::filesystem::path file = directory.GetPath() / pk::ProjectSettingsFileName;

   WriteText(file, R"({"format": "Pikzel Project", "version": 1, "collisionLayers": [
      {"name": "Ground", "collidesWith": ["Mover"]},
      {"name": "Mover"}
   ]})");
   const pk::CollisionLayers layers = pk::LoadProjectSettings(directory.GetPath()).collisionLayers;
   REQUIRE(layers.GetLayerCount() == 2);
   CHECK(layers.DoCollide(1, 0));
   CHECK_FALSE(layers.DoCollide(1, 1));

   WriteText(file, R"({"format": "Pikzel Project", "version": 1, "collisionLayers": [{"name": "Ground", "collidesWith": ["Grund"]}]})");
   CHECK_THROWS(pk::LoadProjectSettings(directory.GetPath()));
   WriteText(file, R"({"format": "Pikzel Project", "version": 1, "collisionLayers": [{"name": "A"}, {"name": "A"}]})");
   CHECK_THROWS(pk::LoadProjectSettings(directory.GetPath()));
}


TEST_CASE("The fixed update rate is saved only when it is not the default, and must be in range", "[asset][project]") {
   const TemporaryDirectory directory("ProjectSettingsFixedUpdateRate");
   pk::SaveProjectSettings(directory.GetPath(), {});
   CHECK(ReadText(directory.GetPath() / pk::ProjectSettingsFileName).find("fixedUpdateRate") == std::string::npos);
   CHECK(pk::LoadProjectSettings(directory.GetPath()).fixedUpdateRate == pk::DefaultFixedUpdateRate);

   pk::SaveProjectSettings(directory.GetPath(), {.fixedUpdateRate = 50.0f});
   CHECK(pk::LoadProjectSettings(directory.GetPath()).fixedUpdateRate == 50.0f);

   WriteText(directory.GetPath() / pk::ProjectSettingsFileName, R"({"format": "Pikzel Project", "version": 1, "fixedUpdateRate": 0})");
   CHECK_THROWS(pk::LoadProjectSettings(directory.GetPath()));
   WriteText(directory.GetPath() / pk::ProjectSettingsFileName, R"({"format": "Pikzel Project", "version": 1, "fixedUpdateRate": 5000})");
   CHECK_THROWS(pk::LoadProjectSettings(directory.GetPath()));
}


TEST_CASE("The game's window is saved only where it differs from the defaults, and must be a sensible size", "[asset][project]") {
   const TemporaryDirectory directory("ProjectSettingsWindow");
   const std::filesystem::path file = directory.GetPath() / pk::ProjectSettingsFileName;
   pk::SaveProjectSettings(directory.GetPath(), {});
   CHECK(ReadText(file).find("window") == std::string::npos);
   CHECK(pk::LoadProjectSettings(directory.GetPath()).window == pk::GameWindowSettings{});

   pk::ProjectSettings settings;
   settings.window = {.title = "Courier", .width = 1920, .height = 1080, .isFullscreen = true};
   pk::SaveProjectSettings(directory.GetPath(), settings);
   CHECK(pk::LoadProjectSettings(directory.GetPath()).window == settings.window);

   // Only the fields that differ are written, so that a hand-edited file stays short.
   settings.window = {.isFullscreen = true};
   pk::SaveProjectSettings(directory.GetPath(), settings);
   const std::string text = ReadText(file);
   CHECK(text.find("isFullscreen") != std::string::npos);
   CHECK(text.find("width") == std::string::npos);
   CHECK(pk::LoadProjectSettings(directory.GetPath()).window == settings.window);

   for (const std::string_view window : {R"({"width": 0})", R"({"height": 20000})", R"({"isFullscreen": "yes"})", R"({"title": 7})", R"([])"}) {
      CAPTURE(window);
      WriteText(file, std::string(R"({"format": "Pikzel Project", "version": 2, "window": )") + std::string(window) + "}");
      CHECK_THROWS(pk::LoadProjectSettings(directory.GetPath()));
   }
}


TEST_CASE("A settings file that cannot be read is an error, not the defaults", "[asset][project]") {
   const TemporaryDirectory directory("ProjectSettingsInvalid");
   const std::filesystem::path file = directory.GetPath() / pk::ProjectSettingsFileName;

   WriteText(file, "{ not json");
   CHECK_THROWS(pk::LoadProjectSettings(directory.GetPath()));

   WriteText(file, R"({"format": "Something Else", "version": 1})");
   CHECK_THROWS(pk::LoadProjectSettings(directory.GetPath()));

   WriteText(file, R"({"format": "Pikzel Project", "version": 99})");
   CHECK_THROWS(pk::LoadProjectSettings(directory.GetPath()));
}


TEST_CASE("A new project has a settings file with no startup scene", "[asset][project]") {
   const TemporaryDirectory directory("ProjectSettingsNewProject");
   const std::filesystem::path project = directory.GetPath() / "Game";
   pk::AssetDatabase::CreateProject(project);
   CHECK(std::filesystem::exists(project / pk::ProjectSettingsFileName));
   CHECK(pk::LoadProjectSettings(project).startupScene.IsNull());
}


TEST_CASE("Paths are found relative to the Assets folder only if they are inside it", "[asset][project]") {
   const TemporaryDirectory directory("AssetsRelative");
   const std::filesystem::path project = directory.GetPath() / "Game";
   pk::AssetDatabase::CreateProject(project);
   const pk::AssetDatabase database(project);
   const std::filesystem::path scenes = project / "Assets" / "Scenes";

   // Inside, whether or not the file exists yet (a scene about to be saved does not).
   WriteText(scenes / "Main.pkscene", "{}");
   CHECK(database.GetAssetsRelativePath(scenes / "Main.pkscene") == (std::filesystem::path("Scenes") / "Main.pkscene"));
   CHECK(database.GetAssetsRelativePath(scenes / "New.pkscene") == (std::filesystem::path("Scenes") / "New.pkscene"));
   CHECK(database.GetAssetsRelativePath(scenes / ".." / "A.pkscene") == std::filesystem::path("A.pkscene"));

   // Outside: elsewhere in the project, the generated Library, a sibling whose name starts the
   // same, escaping with "..", and the Assets folder itself.
   CHECK_FALSE(database.GetAssetsRelativePath(project / "Scenes" / "Level.pkscene"));
   CHECK_FALSE(database.GetAssetsRelativePath(project / "Library" / "A.pkscene"));
   CHECK_FALSE(database.GetAssetsRelativePath(project / "AssetsOld" / "A.pkscene"));
   CHECK_FALSE(database.GetAssetsRelativePath(scenes / ".." / ".." / "Escape.pkscene"));
   CHECK_FALSE(database.GetAssetsRelativePath(project / "Assets"));

#if defined(_WIN32)
   // Windows file names ignore case, and paths typed by people or returned by dialogs do not
   // always match the case on disk.
   CHECK(database.GetAssetsRelativePath(project / "ASSETS" / "scenes" / "Main.pkscene") == (std::filesystem::path("Scenes") / "Main.pkscene"));
#endif
}


TEST_CASE("The audio mix is saved by bus name, and left out while it is the default", "[asset][project]") {
   const TemporaryDirectory directory("ProjectSettingsMix");
   const std::filesystem::path file = directory.GetPath() / pk::ProjectSettingsFileName;
   pk::ProjectSettings settings;
   pk::SaveProjectSettings(directory.GetPath(), settings);
   CHECK_FALSE(ReadText(file).contains("audioBuses"));
   CHECK(pk::LoadProjectSettings(directory.GetPath()).audioMix == pk::AudioMix{});

   settings.audioMix.volumes[pk::GetBusIndex(pk::AudioBus::Music)] = 0.7f;
   pk::SaveProjectSettings(directory.GetPath(), settings);
   CHECK(ReadText(file).contains(R"("Music": 0.7)"));
   CHECK_FALSE(ReadText(file).contains("Effects"));
   CHECK(pk::LoadProjectSettings(directory.GetPath()).audioMix == settings.audioMix);

   WriteText(file, R"({"format": "Pikzel Project", "version": 2, "audioBuses": {"Musik": 0.7}})");
   CHECK_THROWS(pk::LoadProjectSettings(directory.GetPath()));
   WriteText(file, R"({"format": "Pikzel Project", "version": 2, "audioBuses": {"Music": -1}})");
   CHECK_THROWS(pk::LoadProjectSettings(directory.GetPath()));
}


TEST_CASE("Saving project settings leaves a file that cannot be read as it is", "[asset][project]") {
   const TemporaryDirectory directory("ProjectSettingsUnreadable");
   const std::filesystem::path file = directory.GetPath() / pk::ProjectSettingsFileName;
   // An action without a name, two with the same one, and a file that is not JSON.
   const std::string_view text = GENERATE(
      R"({"format": "Pikzel Project", "version": 2, "inputActions": [{"name": "", "type": "Button", "bindings": [{"key": "Space"}]}]})",
      R"({"format": "Pikzel Project", "version": 2, "inputActions": [{"name": "Jump", "type": "Button"}, {"name": "Jump", "type": "Button"}]})",
      R"({"format": )"
   );
   WriteText(file, text);
   CHECK_THROWS(pk::SaveProjectSettings(directory.GetPath(), {.fixedUpdateRate = 50.0f}));
   CHECK(ReadText(file) == text);

   // Once it is corrected, settings are saved again.
   WriteText(file, R"({"format": "Pikzel Project", "version": 2})");
   pk::SaveProjectSettings(directory.GetPath(), {.fixedUpdateRate = 50.0f});
   CHECK(pk::LoadProjectSettings(directory.GetPath()).fixedUpdateRate == 50.0f);
}


TEST_CASE("Project settings holding numbers JSON cannot hold still save a file that loads", "[asset][project]") {
   const TemporaryDirectory directory("ProjectSettingsNonFinite");
   pk::ProjectSettings settings;
   settings.inputActions = {{.name = "Move", .type = pk::InputActionType::Axis, .deadZone = std::numeric_limits<float>::quiet_NaN(), .bindings = {{.source = pk::Key::W, .scale = -std::numeric_limits<float>::infinity()}}}};
   pk::SaveProjectSettings(directory.GetPath(), settings);
   const pk::ProjectSettings loaded = pk::LoadProjectSettings(directory.GetPath());
   REQUIRE(loaded.inputActions.size() == 1);
   CHECK(loaded.inputActions[0].deadZone == 0.0f);
   CHECK(loaded.inputActions[0].bindings.at(0).scale == -std::numeric_limits<float>::max());
}
