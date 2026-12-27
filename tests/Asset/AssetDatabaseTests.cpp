#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Audio/Mixer.h"
#include "Pikzel/Core/Async.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Graph/GraphSerializer.h"
#include "Pikzel/Graph/NodeRegistry.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelAssetPipeline/BoneMaskFile.h"
#include "PikzelAssetPipeline/CollisionCooking.h"
#include "PikzelAssetPipeline/MaterialFile.h"
#include "PikzelAssetPipeline/RagdollFile.h"
#include "Audio/WavFile.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>
#include <spdlog/sinks/ringbuffer_sink.h>

#include <rtm/vector4f.h>

#include <algorithm>
#include <any>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <iterator>
#include <limits>
#include <memory>
#include <ranges>
#include <regex>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace pk = Pikzel;

namespace {

// One triangle (positions only, in Triangle.bin), with a material, placed by a root node
// that also has a child carrying a point light.
constexpr std::string_view s_Gltf = R"({
   "asset": {"version": "2.0"},
   "extensionsUsed": ["KHR_lights_punctual"],
   "extensions": {"KHR_lights_punctual": {"lights": [{"type": "point", "intensity": 100}]}},
   "scene": 0,
   "scenes": [{"nodes": [0]}],
   "nodes": [
      {"name": "Root", "mesh": 0, "translation": [1, 0, 0], "children": [1]},
      {"name": "Lamp", "extensions": {"KHR_lights_punctual": {"light": 0}}}
   ],
   "meshes": [{"name": "Tri", "primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}],
   "materials": [{"name": "Red", "pbrMetallicRoughness": {"baseColorFactor": [1, 0, 0, 1]}}],
   "buffers": [{"uri": "Triangle.bin", "byteLength": 36}],
   "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36}],
   "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]}]
})";

constexpr std::array<float, 9> s_Positions = {0, 0, 0, 1, 0, 0, 0, 1, 0};


void
WriteText(const std::filesystem::path& path, const std::string_view text) {
   std::filesystem::create_directories(path.parent_path());
   std::ofstream(path, std::ios::binary) << text;
}


void
WriteTriangle(const std::filesystem::path& directory) {
   WriteText(directory / "Triangle.gltf", s_Gltf);
   const auto bytes = std::as_bytes(std::span(s_Positions));
   std::ofstream(directory / "Triangle.bin", std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}


// A 2x1 Radiance HDR panorama, uncompressed: (1, 0.5, 0.25) and (6, 4, 2). See the HDR test
// in ImageTests.cpp for the encoding.
void
WritePanorama(const std::filesystem::path& path) {
   std::string file = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 1 +X 2\n";
   for (const int value : {128, 64, 32, 129, 192, 128, 64, 131}) {
      file.push_back(static_cast<char>(value));
   }
   WriteText(path, file);
}


std::string
ReadText(const std::filesystem::path& path) {
   std::ifstream file(path, std::ios::binary);
   return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}


// Moves a file's modification time forward, as editing it would.
void
Touch(const std::filesystem::path& path) {
   std::filesystem::last_write_time(path, std::filesystem::last_write_time(path) + std::chrono::seconds(5));
}


// Makes writing source's .meta file fail, on every platform and whatever the user's permissions, by
// putting a folder in the way of the temporary file it is written through. Returns the folder, which
// can be removed to let the .meta be written.
std::filesystem::path
BlockMeta(const std::filesystem::path& source) {
   std::filesystem::path blocker = source;
   blocker += ".meta.tmp";
   std::filesystem::create_directories(blocker);
   return blocker;
}


// A project with Assets/Models/Triangle.gltf.
struct TestProject {
   explicit TestProject(const std::string_view name)
   : directory(name) {
      WriteTriangle(GetModels());
   }

   std::filesystem::path GetModels() const {
      return directory.GetPath() / "Assets" / "Models";
   }

   TemporaryDirectory directory;
};


// Keeps a pool's one worker busy until released, so that jobs queued behind it stay queued.
class WorkerBlocker {
public:
   explicit WorkerBlocker(pk::JobPool& jobs)
   : m_Blocker(pk::Async(jobs, [this] {
      m_IsBlocking = true;
      m_IsBlocking.notify_one();
      m_IsReleased.wait(false);
   })) {
      // Until the worker has taken it, a thread waiting on the pool could take it instead.
      m_IsBlocking.wait(false);
   }

   ~WorkerBlocker() {
      Release();
   }

   void Release() {
      if (!m_IsReleased.exchange(true)) {
         m_IsReleased.notify_one();
         m_Blocker.get();
      }
   }

private:
   std::atomic<bool> m_IsBlocking = false;
   std::atomic<bool> m_IsReleased = false;
   std::future<void> m_Blocker;
};

}


TEST_CASE("Sources get .meta files and compile into assets", "[asset][database]") {
   // No workers: the imports run on the test's thread, in order.
   pk::JobPool jobs;
   const TestProject project("DatabaseCompile");
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();

   REQUIRE(database.GetSources().size() == 1);
   const pk::AssetSource& source = database.GetSources()[0];
   CHECK(source.path == std::filesystem::path("Models") / "Triangle.gltf");
   CHECK(source.state == pk::AssetSourceState::Stale);
   CHECK(std::filesystem::exists(project.GetModels() / "Triangle.gltf.meta"));
   CHECK(std::filesystem::exists(project.directory.GetPath() / "Library" / ".gitignore"));

   const pk::CompileResult result = database.CompileStale(jobs);
   CHECK(result.compiledCount == 1);
   CHECK(result.failedCount == 0);
   CHECK(source.state == pk::AssetSourceState::Compiled);

   // A model, a mesh, a material and two collision meshes, the model's and the mesh's; no textures.
   REQUIRE(source.assets.size() == 5);
   CHECK(source.assets[0].id == source.id);
   CHECK(source.assets[0].type == pk::AssetType::Model);
   CHECK(source.assets[0].name == "Triangle");
   CHECK(source.assets[1].type == pk::AssetType::Mesh);
   CHECK(source.assets[1].name == "Tri");
   CHECK(source.assets[2].type == pk::AssetType::Material);
   CHECK(source.assets[3].type == pk::AssetType::CollisionMesh);
   CHECK(source.assets[4].type == pk::AssetType::CollisionMesh);
   CHECK(result.changedAssets.size() == 5);
   for (const pk::AssetInfo& asset : source.assets) {
      CHECK(std::filesystem::exists(pk::GetCompiledAssetPath(database.GetCompiledDirectory(), asset.id)));
      CHECK(database.FindAsset(asset.id) != nullptr);
   }

   // The runtime loads what was compiled.
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager manager({.directory = database.GetCompiledDirectory()}, backgroundJobs);
   // The handles are kept: an asset lives only as long as a handle to it.
   const auto modelHandle = manager.Load<pk::ModelAsset>(source.id);
   const pk::ModelAsset& model = modelHandle.Wait();
   REQUIRE(model.nodes.size() == 2);
   CHECK(model.nodes[0].mesh == source.assets[1].id);
   CHECK(model.nodes[1].light);
   const auto meshHandle = manager.Load<pk::MeshAsset>(source.assets[1].id);
   const pk::MeshAsset& mesh = meshHandle.Wait();
   CHECK(mesh.vertices.size() == 3);
   CHECK(mesh.submeshes[0].material == source.assets[2].id);
}


TEST_CASE("Unchanged sources are not compiled again, and keep their ids", "[asset][database]") {
   // No workers: the imports run on the test's thread, in order.
   pk::JobPool jobs;
   const TestProject project("DatabaseUnchanged");
   pk::AssetId sourceId;
   pk::AssetId meshId;
   {
      pk::AssetDatabase database(project.directory.GetPath());
      database.Refresh();
      database.CompileStale(jobs);
      sourceId = database.GetSources()[0].id;
      meshId = database.GetSources()[0].assets[1].id;
   }

   // A new database, as in a new run of the editor.
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   CHECK(database.GetSources()[0].id == sourceId);
   CHECK(database.GetSources()[0].state == pk::AssetSourceState::Compiled);
   CHECK(database.CompileStale(jobs).compiledCount == 0);

   // Compiling again gives every asset the same id.
   CHECK(database.CompileAll(jobs).compiledCount == 1);
   CHECK(database.GetSources()[0].assets[1].id == meshId);
}


TEST_CASE("Changing a source, a file it reads, or its settings makes it stale", "[asset][database]") {
   // No workers: the imports run on the test's thread, in order.
   pk::JobPool jobs;
   const TestProject project("DatabaseStale");
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   database.CompileStale(jobs);

   SECTION("the source") {
      Touch(project.GetModels() / "Triangle.gltf");
   }
   SECTION("its buffer") {
      Touch(project.GetModels() / "Triangle.bin");
   }
   SECTION("its .meta file") {
      Touch(project.GetModels() / "Triangle.gltf.meta");
      // Only the contents of a .meta matter: touching it changes nothing.
      database.Refresh();
      CHECK(database.GetSources()[0].state == pk::AssetSourceState::Compiled);
      WriteText(project.GetModels() / "Triangle.gltf.meta", std::format(R"({{"format": "Pikzel Meta", "version": 1, "id": "{}", "importer": "gltf"}})", database.GetSources()[0].id));
   }
   SECTION("a compiled file is missing") {
      std::filesystem::remove(pk::GetCompiledAssetPath(database.GetCompiledDirectory(), database.GetSources()[0].assets[1].id));
   }

   database.Refresh();
   CHECK(database.GetSources()[0].state == pk::AssetSourceState::Stale);
   CHECK(database.CompileStale(jobs).compiledCount == 1);
}


TEST_CASE("Import settings are saved in the .meta file and used when compiling", "[asset][database]") {
   // No workers: the imports run on the test's thread, in order.
   pk::JobPool jobs;
   const TestProject project("DatabaseSettings");
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   database.CompileStale(jobs);
   const pk::AssetId id = database.GetSources()[0].id;

   database.SetImportSettings(id, {.scale = 2.0f, .isLightImportEnabled = false});
   CHECK(database.GetSources()[0].state == pk::AssetSourceState::Stale);
   database.CompileStale(jobs);

   pk::AssetDatabase reopened(project.directory.GetPath());
   reopened.Refresh();
   CHECK(reopened.GetSources()[0].settings.scale == 2.0f);
   CHECK_FALSE(reopened.GetSources()[0].settings.isLightImportEnabled);

   const pk::ModelAsset model = pk::ReadAssetFile<pk::ModelAsset>(database.GetCompiledDirectory(), id);
   CHECK(rtm::vector_get_x(model.nodes[0].localTransform.translation) == 2.0f);
   CHECK_FALSE(model.nodes[1].light);
}


TEST_CASE("Collision meshes are cooked for a model unless its settings say not to", "[asset][database][physics]") {
   pk::JobPool jobs;
   const TestProject project("DatabaseCookCollision");
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   database.CompileStale(jobs);
   const pk::AssetId id = database.GetSources()[0].id;
   const pk::AssetId collisionId = pk::GetCollisionMeshId(id);
   const auto countCollisionMeshes = [&] {
      return std::ranges::count(database.GetSources()[0].assets, pk::AssetType::CollisionMesh, &pk::AssetInfo::type);
   };

   // On unless turned off: one for the mesh, and one for the whole model.
   CHECK(countCollisionMeshes() == 2);
   CHECK(database.FindAsset(collisionId) != nullptr);
   CHECK_NOTHROW(pk::ReadAssetFile<pk::CollisionMeshAsset>(database.GetCompiledDirectory(), collisionId));

   // Turned off, the ones cooked before go too, and the rest of the model stays.
   database.SetImportSettings(id, {.isCollisionCookingEnabled = false});
   CHECK(database.GetSources()[0].state == pk::AssetSourceState::Stale);
   database.CompileStale(jobs);
   CHECK(countCollisionMeshes() == 0);
   CHECK(database.FindAsset(collisionId) == nullptr);
   CHECK_THROWS(pk::ReadAssetFile<pk::CollisionMeshAsset>(database.GetCompiledDirectory(), collisionId));
   CHECK_NOTHROW(pk::ReadAssetFile<pk::ModelAsset>(database.GetCompiledDirectory(), id));

   pk::AssetDatabase reopened(project.directory.GetPath());
   reopened.Refresh();
   CHECK_FALSE(reopened.GetSources()[0].settings.isCollisionCookingEnabled);
}


TEST_CASE("Root motion and clip settings are saved in the .meta file, readably", "[asset][database][animation]") {
   const TestProject project("DatabaseClipSettings");
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   const pk::AssetId id = database.GetSources()[0].id;

   // A model without them has neither in its .meta.
   CHECK(ReadText(project.GetModels() / "Triangle.gltf.meta").find("rootMotion") == std::string::npos);

   pk::ModelImportSettings settings;
   settings.rootMotion = {.joint = "root", .mask = {.translationAxes = {true, true, false}, .rotation = pk::RootMotionRotation::Full}};
   settings.clips["Walk"].events = {{.name = "FootDown", .time = 0.25f}};
   settings.clips["Climb"].warpWindows = {{.name = "Ledge", .startTime = 0.2f, .endTime = 0.6f, .isRotationWarped = false, .contactJoint = "hand_l"}};
   settings.clips["Idle"].rootMotion = pk::RootMotionSettings{.isDiscarded = true};
   settings.clips["Idle"].curves = {{.name = "Smile", .keys = {{.time = 0.0f, .value = 0.5f}, {.time = 1.0f, .value = 1.0f}}}, {.name = "Empty"}};
   settings.areFootPlantCurvesMade = false;
   database.SetImportSettings(id, settings);

   const std::string meta = ReadText(project.GetModels() / "Triangle.gltf.meta");
   CHECK(meta.find(R"("translation": "xy")") != std::string::npos);
   CHECK(meta.find(R"("rotation": "full")") != std::string::npos);

   pk::AssetDatabase reopened(project.directory.GetPath());
   reopened.Refresh();
   CHECK(reopened.GetSources()[0].settings == settings);

   // Words it does not know are errors, rather than silently becoming defaults.
   const auto withRotation = [&](const std::string_view rotation) {
      return std::format(R"({{"format": "Pikzel Meta", "version": 1, "id": "{}", "importer": "gltf", "settings": {{"rootMotion": {{"joint": "root", "rotation": "{}"}}}}}})", id, rotation);
   };
   WriteText(project.GetModels() / "Triangle.gltf.meta", withRotation("sideways"));
   pk::AssetDatabase invalid(project.directory.GetPath());
   invalid.Refresh();
   CHECK(invalid.GetSources().empty());
   WriteText(project.GetModels() / "Triangle.gltf.meta", withRotation("none"));
   pk::AssetDatabase valid(project.directory.GetPath());
   valid.Refresh();
   REQUIRE(valid.GetSources().size() == 1);
   CHECK(valid.GetSources()[0].settings.rootMotion.mask.rotation == pk::RootMotionRotation::None);
}


TEST_CASE("Moving a source with its .meta keeps its id; removing it removes its assets", "[asset][database]") {
   // No workers: the imports run on the test's thread, in order.
   pk::JobPool jobs;
   const TestProject project("DatabaseMove");
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   database.CompileStale(jobs);
   const pk::AssetSource source = database.GetSources()[0];

   SECTION("moved with its .meta") {
      const std::filesystem::path moved = project.directory.GetPath() / "Assets" / "Moved";
      WriteTriangle(moved);
      std::filesystem::rename(project.GetModels() / "Triangle.gltf.meta", moved / "Triangle.gltf.meta");
      std::filesystem::remove_all(project.GetModels());

      database.Refresh();
      REQUIRE(database.GetSources().size() == 1);
      CHECK(database.GetSources()[0].id == source.id);
      CHECK(database.GetSources()[0].path == std::filesystem::path("Moved") / "Triangle.gltf");
   }
   SECTION("removed, leaving its .meta") {
      std::filesystem::remove(project.GetModels() / "Triangle.gltf");
      database.Refresh();
      CHECK(database.GetSources().empty());
      REQUIRE(database.GetOrphanedMetaFiles().size() == 1);
      CHECK(database.GetOrphanedMetaFiles()[0] == std::filesystem::path("Models") / "Triangle.gltf.meta");
      for (const pk::AssetInfo& asset : source.assets) {
         CHECK_FALSE(std::filesystem::exists(pk::GetCompiledAssetPath(database.GetCompiledDirectory(), asset.id)));
      }
   }
}


TEST_CASE("A copy of a source with its .meta gets a new id", "[asset][database]") {
   const TestProject project("DatabaseCopy");
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();

   const std::filesystem::path copy = project.directory.GetPath() / "Assets" / "Zcopy";
   WriteTriangle(copy);
   std::filesystem::copy_file(project.GetModels() / "Triangle.gltf.meta", copy / "Triangle.gltf.meta");

   database.Refresh();
   REQUIRE(database.GetSources().size() == 2);
   CHECK(database.GetSources()[0].id != database.GetSources()[1].id);
}


TEST_CASE("A source that fails to compile is reported, and not retried until it changes", "[asset][database]") {
   // No workers: the imports run on the test's thread, in order.
   pk::JobPool jobs;
   const TestProject project("DatabaseFailure");
   std::filesystem::remove(project.GetModels() / "Triangle.bin");
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();

   const pk::CompileResult result = database.CompileStale(jobs);
   CHECK(result.failedCount == 1);
   CHECK(database.GetSources()[0].state == pk::AssetSourceState::Failed);
   CHECK_FALSE(database.GetSources()[0].error.empty());

   database.Refresh();
   CHECK(database.GetSources()[0].state == pk::AssetSourceState::Failed);
   CHECK(database.CompileStale(jobs).failedCount == 0);

   // Fixed: compiles.
   WriteTriangle(project.GetModels());
   Touch(project.GetModels() / "Triangle.gltf");
   database.Refresh();
   CHECK(database.CompileStale(jobs).compiledCount == 1);
}


TEST_CASE("An invalid .meta file is reported and left alone", "[asset][database]") {
   const TestProject project("DatabaseBadMeta");
   WriteText(project.GetModels() / "Triangle.gltf.meta", "{ not json");
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   CHECK(database.GetSources().empty());

   std::ifstream file(project.GetModels() / "Triangle.gltf.meta");
   const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
   CHECK(text == "{ not json");
}


TEST_CASE("A refresh that fails leaves the database as it was", "[asset][database]") {
   const TestProject project("DatabaseFailedRefresh");
   pk::AssetDatabase database(project.directory.GetPath());
   pk::JobPool jobs({.name = "Test", .threadCount = 1});
   database.Refresh();
   database.CompileStale(jobs);
   REQUIRE(database.GetSources().size() == 1);
   const pk::AssetSource before = database.GetSources().front();
   REQUIRE_FALSE(before.assets.empty());

   // With no Assets folder there is nothing to scan.
   const std::filesystem::path hidden = project.directory.GetPath() / "Hidden";
   std::filesystem::rename(database.GetAssetsDirectory(), hidden);
   CHECK_THROWS(database.Refresh());
   std::filesystem::rename(hidden, database.GetAssetsDirectory());

   REQUIRE(database.GetSources().size() == 1);
   CHECK(database.GetSources().front().id == before.id);
   for (const pk::AssetInfo& asset : before.assets) {
      const pk::AssetInfo* found = database.FindAsset(asset.id);
      REQUIRE(found != nullptr);
      CHECK(found->name == asset.name);
   }
   // The sources known before can still be compiled.
   database.StartCompile(std::span(&before.id, 1), jobs);
   CHECK(database.WaitForCompile().compiledCount == 1);
}


TEST_CASE("A source whose .meta file cannot be written is skipped, and the rest are found", "[asset][database]") {
   // No workers: the imports run on the test's thread, in order.
   pk::JobPool jobs;
   const TestProject project("DatabaseUnwritableMeta");
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   database.CompileStale(jobs);
   REQUIRE(database.GetSources().size() == 1);
   const pk::AssetSource triangle = database.GetSources().front();
   REQUIRE_FALSE(triangle.assets.empty());

   SECTION("a new source") {
      // Before the other new source, and Triangle.gltf, in order of path.
      const std::filesystem::path blocked = project.GetModels() / "Blocked.hdr";
      WritePanorama(blocked);
      WritePanorama(project.GetModels() / "Panorama.hdr");
      const std::filesystem::path blocker = BlockMeta(blocked);

      database.Refresh();
      CHECK(database.GetSources().size() == 2);
      CHECK(database.FindSource(std::filesystem::path("Models") / "Panorama.hdr") != nullptr);
      CHECK(database.FindSource(triangle.id) != nullptr);
      REQUIRE(database.GetSourcesWithoutId().size() == 1);
      CHECK(database.GetSourcesWithoutId().front().path == std::filesystem::path("Models") / "Blocked.hdr");
      CHECK_FALSE(database.GetSourcesWithoutId().front().error.empty());

      std::filesystem::remove(blocker);
      database.Refresh();
      CHECK(database.GetSources().size() == 3);
      CHECK(database.GetSourcesWithoutId().empty());
   }
   SECTION("a copy that needs a new id") {
      const std::filesystem::path copy = project.directory.GetPath() / "Assets" / "Zcopy";
      WriteTriangle(copy);
      std::filesystem::copy_file(project.GetModels() / "Triangle.gltf.meta", copy / "Triangle.gltf.meta");
      BlockMeta(copy / "Triangle.gltf");

      database.Refresh();
      REQUIRE(database.GetSources().size() == 1);
      CHECK(database.GetSources().front().path == triangle.path);
      REQUIRE(database.GetSourcesWithoutId().size() == 1);
      CHECK(database.GetSourcesWithoutId().front().path == std::filesystem::path("Zcopy") / "Triangle.gltf");
   }
   SECTION("a compiled source whose .meta was deleted keeps its compiled assets") {
      const std::filesystem::path meta = project.GetModels() / "Triangle.gltf.meta";
      const std::filesystem::path saved = project.directory.GetPath() / "Saved.meta";
      std::filesystem::rename(meta, saved);
      BlockMeta(project.GetModels() / "Triangle.gltf");

      database.Refresh();
      CHECK(database.GetSources().empty());
      CHECK(database.GetSourcesWithoutId().size() == 1);

      std::filesystem::rename(saved, meta);
      database.Refresh();
      REQUIRE(database.GetSources().size() == 1);
      CHECK(database.GetSources().front().id == triangle.id);
      CHECK(database.GetSources().front().state == pk::AssetSourceState::Compiled);
   }
}


TEST_CASE("Sound files compile into audio clip assets at the mixer's rate", "[asset][database][audio]") {
   pk::JobPool jobs;
   const TestProject project("DatabaseAudio");
   const std::filesystem::path sounds = project.directory.GetPath() / "Assets" / "Sounds";
   std::filesystem::create_directories(sounds);
   const std::vector<int16_t> samples(24000, 1000); // a second at 24 kHz
   const std::vector<std::byte> wav = MakeWav(24000, 1, samples);
   std::ofstream(sounds / "Hum.wav", std::ios::binary).write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();

   const pk::AssetSource* source = nullptr;
   for (const pk::AssetSource& candidate : database.GetSources()) {
      if (candidate.path.extension() == ".wav") {
         source = &candidate;
      }
   }
   REQUIRE(source != nullptr);
   CHECK(source->importer == pk::AssetImporter::Audio);
   CHECK(ReadText(sounds / "Hum.wav.meta").find(R"("importer": "audio")") != std::string::npos);

   const pk::CompileResult result = database.CompileStale(jobs);
   CHECK(result.failedCount == 0);
   REQUIRE(source->assets.size() == 1);
   CHECK(source->assets[0].id == source->id);
   CHECK(source->assets[0].type == pk::AssetType::AudioClip);
   CHECK(source->assets[0].name == "Hum");

   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 1});
   pk::AssetManager manager({.directory = database.GetCompiledDirectory()}, backgroundJobs);
   const auto handle = manager.Load<pk::AudioClipAsset>(source->id);
   const pk::AudioClipAsset& clip = handle.Wait();
   CHECK(clip.clip.sampleRate == pk::Mixer::SampleRate);
   CHECK(clip.clip.channelCount == 1);
   CHECK(clip.clip.GetFrameCount() > 47900);
   CHECK(clip.clip.GetFrameCount() < 48100);
}


TEST_CASE("HDR panoramas compile into environment assets", "[asset][database]") {
   // No workers: the imports run on the test's thread, in order.
   pk::JobPool jobs;
   const TestProject project("DatabaseHdr");
   const std::filesystem::path skies = project.directory.GetPath() / "Assets" / "Skies";
   WritePanorama(skies / "Noon.hdr");
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();

   const pk::AssetSource* source = nullptr;
   for (const pk::AssetSource& candidate : database.GetSources()) {
      if (candidate.path.extension() == ".hdr") {
         source = &candidate;
      }
   }
   REQUIRE(source != nullptr);
   CHECK(source->importer == pk::AssetImporter::Hdr);
   // The .meta names its importer, and has no settings to give.
   const std::string meta = ReadText(skies / "Noon.hdr.meta");
   CHECK(meta.find(R"("importer": "hdr")") != std::string::npos);
   CHECK(meta.find("settings") == std::string::npos);
   CHECK_THROWS_AS(database.SetImportSettings(source->id, pk::ModelImportSettings{}), std::runtime_error);

   const pk::CompileResult result = database.CompileStale(jobs);
   CHECK(result.failedCount == 0);
   REQUIRE(source->assets.size() == 1);
   CHECK(source->assets[0].id == source->id);
   CHECK(source->assets[0].type == pk::AssetType::Environment);
   CHECK(source->assets[0].name == "Noon");

   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager manager({.directory = database.GetCompiledDirectory()}, backgroundJobs);
   const auto handle = manager.Load<pk::EnvironmentAsset>(source->id);
   const pk::EnvironmentAsset& environment = handle.Wait();
   CHECK(environment.panorama.width == 2);
   CHECK(environment.panorama.height == 1);
   CHECK(environment.panorama.texels[4] == 6.0f);

   // Compiled once, it is not compiled again.
   database.Refresh();
   CHECK(database.CompileStale(jobs).compiledCount == 0);
}


// A square uncompressed TGA, 32 bits a texel, top row first, every texel opaque with red and green
// 128 and the given blue: mid grey, or with blue 255 a flat normal map.
void
WriteTga(const std::filesystem::path& path, const char size = 2, const uint8_t blue = 128) {
   std::string file = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, size, 0, size, 0, 32, 0x28};
   for (int texel = 0; texel < size * size; ++texel) {
      file += {static_cast<char>(blue), static_cast<char>(128), static_cast<char>(128), static_cast<char>(255)};
   }
   WriteText(path, file);
}


TEST_CASE("Image files are guessed to be data or color by their names", "[asset][database][texture]") {
   CHECK(pk::GuessTextureColorSpace("Brick.png") == pk::ColorSpace::Srgb);
   CHECK(pk::GuessTextureColorSpace("Brick_Diffuse.png") == pk::ColorSpace::Srgb);
   CHECK(pk::GuessTextureColorSpace("Brick_Normal.png") == pk::ColorSpace::Linear);
   CHECK(pk::GuessTextureColorSpace("brick-roughness.jpg") == pk::ColorSpace::Linear);
   CHECK(pk::GuessTextureColorSpace("BrickMetallic.tga") == pk::ColorSpace::Linear);
   CHECK(pk::GuessTextureColorSpace("Cat_AO.png") == pk::ColorSpace::Linear);
   CHECK(pk::GuessTextureColorSpace("Hair_Opacity.png") == pk::ColorSpace::Linear);
   // Whole words only.
   CHECK(pk::GuessTextureColorSpace("Enormous.png") == pk::ColorSpace::Srgb);
   CHECK(pk::GuessTextureColorSpace("Metalwork_Albedo.png") == pk::ColorSpace::Srgb);
}


TEST_CASE("Image files compile into textures with the settings in their .meta", "[asset][database][texture]") {
   // No workers: the imports run on the test's thread, in order.
   pk::JobPool jobs;
   const TestProject project("DatabaseTexture");
   const std::filesystem::path textures = project.directory.GetPath() / "Assets" / "Textures";
   WriteTga(textures / "Brick.tga");
   WriteTga(textures / "Brick_Normal.tga");
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();

   const auto findSource = [&](const std::string_view fileName) {
      const auto found = std::ranges::find(database.GetSources(), std::filesystem::path(fileName), [](const pk::AssetSource& source) {
         return source.path.filename();
      });
      REQUIRE(found != database.GetSources().end());
      return &*found;
   };
   const pk::AssetSource* color = findSource("Brick.tga");
   const pk::AssetSource* normal = findSource("Brick_Normal.tga");
   CHECK(color->importer == pk::AssetImporter::Texture);
   // A new .meta takes its color space from the file's name.
   CHECK(color->textureSettings.colorSpace == pk::ColorSpace::Srgb);
   CHECK(normal->textureSettings.colorSpace == pk::ColorSpace::Linear);
   const std::string meta = ReadText(textures / "Brick_Normal.tga.meta");
   CHECK(meta.find(R"("importer": "texture")") != std::string::npos);
   CHECK(meta.find(R"("colorSpace": "linear")") != std::string::npos);
   CHECK(meta.find(R"("mipmaps": true)") != std::string::npos);
   // Each kind of source takes only its own kind of settings.
   CHECK_THROWS_AS(database.SetImportSettings(color->id, pk::ModelImportSettings{}), std::runtime_error);
   CHECK_THROWS_AS(database.SetImportSettings(database.GetSources()[0].id, pk::TextureImportSettings{}), std::runtime_error);

   const pk::CompileResult result = database.CompileStale(jobs);
   CHECK(result.failedCount == 0);
   REQUIRE(normal->assets.size() == 1);
   CHECK(normal->assets[0].id == normal->id);
   CHECK(normal->assets[0].type == pk::AssetType::Texture);
   CHECK(normal->assets[0].name == "Brick_Normal");
   pk::TextureAsset texture = pk::ReadAssetFile<pk::TextureAsset>(database.GetCompiledDirectory(), normal->id);
   CHECK(texture.width == 2);
   CHECK(texture.mipCount == 2);
   CHECK(texture.colorSpace == pk::ColorSpace::Linear);

   // New settings are saved, make it stale, and are compiled with.
   database.SetImportSettings(normal->id, pk::TextureImportSettings{.colorSpace = pk::ColorSpace::Srgb, .isMipmapped = false});
   CHECK(normal->state == pk::AssetSourceState::Stale);
   database.CompileStale(jobs);
   texture = pk::ReadAssetFile<pk::TextureAsset>(database.GetCompiledDirectory(), normal->id);
   CHECK(texture.mipCount == 1);
   CHECK(texture.colorSpace == pk::ColorSpace::Srgb);

   pk::AssetDatabase reopened(project.directory.GetPath());
   reopened.Refresh();
   const pk::AssetSource* reopenedNormal = reopened.FindSource(normal->id);
   REQUIRE(reopenedNormal != nullptr);
   CHECK(reopenedNormal->textureSettings == pk::TextureImportSettings{.colorSpace = pk::ColorSpace::Srgb, .isMipmapped = false});
   CHECK(reopenedNormal->state == pk::AssetSourceState::Compiled);
}


TEST_CASE("Textures are compressed as their name, contents and settings say", "[asset][database][texture]") {
   // No workers: the imports run on the test's thread, in order.
   pk::JobPool jobs;
   const TestProject project("DatabaseTextureCompression");
   const std::filesystem::path textures = project.directory.GetPath() / "Assets" / "Textures";
   WriteTga(textures / "Brick.tga", 8);
   WriteTga(textures / "Brick_Normal.tga", 8, 255);
   WriteTga(textures / "Packed_Normal.tga", 8, 0); // named as a normal map, but with no z in blue
   WriteTga(textures / "Small.tga", 2);
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();

   const auto findId = [&](const std::string_view fileName) {
      const auto found = std::ranges::find(database.GetSources(), std::filesystem::path(fileName), [](const pk::AssetSource& source) {
         return source.path.filename();
      });
      REQUIRE(found != database.GetSources().end());
      return found->id;
   };
   const auto getFormat = [&](const std::string_view fileName) {
      return pk::ReadAssetFile<pk::TextureAsset>(database.GetCompiledDirectory(), findId(fileName)).format;
   };

   CHECK(database.CompileStale(jobs).failedCount == 0);
   CHECK(getFormat("Brick.tga") == pk::ImageFormat::BC7);
   CHECK(getFormat("Brick_Normal.tga") == pk::ImageFormat::BC5);
   CHECK(getFormat("Packed_Normal.tga") == pk::ImageFormat::BC7);
   CHECK(getFormat("Small.tga") == pk::ImageFormat::RGBA8);

   // Settings overrule what Automatic chooses, and are saved.
   database.SetImportSettings(findId("Brick.tga"), pk::TextureImportSettings{.compression = pk::TextureCompression::None});
   database.SetImportSettings(findId("Brick_Normal.tga"), pk::TextureImportSettings{.colorSpace = pk::ColorSpace::Linear, .compression = pk::TextureCompression::Standard});
   database.SetImportSettings(findId("Packed_Normal.tga"), pk::TextureImportSettings{.colorSpace = pk::ColorSpace::Linear, .compression = pk::TextureCompression::NormalMap});
   CHECK(ReadText(textures / "Packed_Normal.tga.meta").find(R"("compression": "normalMap")") != std::string::npos);
   database.Refresh();
   CHECK(database.CompileStale(jobs).compiledCount == 3);
   CHECK(getFormat("Brick.tga") == pk::ImageFormat::RGBA8);
   CHECK(getFormat("Brick_Normal.tga") == pk::ImageFormat::BC7);
   CHECK(getFormat("Packed_Normal.tga") == pk::ImageFormat::BC5);

   // A .meta from before there was a setting is Automatic, and an unknown word is an error.
   const std::string meta = ReadText(textures / "Brick.tga.meta");
   WriteText(textures / "Brick.tga.meta", std::regex_replace(meta, std::regex(R"(,\s*"compression": "none")"), ""));
   database.Refresh();
   CHECK(database.FindSource(findId("Brick.tga"))->textureSettings.compression == pk::TextureCompression::Automatic);
   CHECK(database.CompileStale(jobs).compiledCount == 1);
   CHECK(getFormat("Brick.tga") == pk::ImageFormat::BC7);
   WriteText(textures / "Brick.tga.meta", std::regex_replace(meta, std::regex("\"none\""), "\"zip\""));
   database.Refresh();
   CHECK_FALSE(std::ranges::contains(database.GetSources(), std::filesystem::path("Brick.tga"), [](const pk::AssetSource& source) {
      return source.path.filename();
   }));
}


// s_Gltf with two more materials, each with a base color texture from an image file beside the
// Models folder: Brick.tga, and Brick_Normal.tga (a normal map used as color, which its name
// says it is not).
std::string
MakeTexturedGltf() {
   std::string gltf(s_Gltf);
   const std::string_view materials = R"("materials": [{"name": "Red", "pbrMetallicRoughness": {"baseColorFactor": [1, 0, 0, 1]}}],)";
   gltf.replace(gltf.find(materials), materials.size(), R"("materials": [
      {"name": "Red", "pbrMetallicRoughness": {"baseColorFactor": [1, 0, 0, 1]}},
      {"name": "Brick", "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}},
      {"name": "Bumpy", "pbrMetallicRoughness": {"baseColorTexture": {"index": 1}}}
   ],
   "textures": [{"source": 0}, {"source": 1}],
   "images": [{"name": "Brick", "uri": "../Textures/Brick.tga"}, {"name": "Bumpy", "uri": "../Textures/Brick_Normal.tga"}],)");
   return gltf;
}


TEST_CASE("Models share the textures of the image files they use, in the color space they need", "[asset][database][texture]") {
   // No workers: the imports run on the test's thread, in order.
   pk::JobPool jobs;
   const TestProject project("DatabaseSharedTextures");
   const std::filesystem::path textures = project.directory.GetPath() / "Assets" / "Textures";
   WriteTga(textures / "Brick.tga");
   WriteTga(textures / "Brick_Normal.tga");
   WriteText(project.GetModels() / "First.gltf", MakeTexturedGltf());
   WriteText(project.GetModels() / "Second.gltf", MakeTexturedGltf());
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();

   const auto findSource = [&](const std::string_view fileName) {
      const auto found = std::ranges::find(database.GetSources(), std::filesystem::path(fileName), [](const pk::AssetSource& source) {
         return source.path.filename();
      });
      REQUIRE(found != database.GetSources().end());
      return &*found;
   };
   const pk::AssetSource* brick = findSource("Brick.tga");
   const pk::AssetSource* bumpy = findSource("Brick_Normal.tga");
   std::array<const pk::AssetSource*, 2> models = {findSource("First.gltf"), findSource("Second.gltf")};

   const auto readMaterial = [&](const pk::AssetSource& model, const std::string_view name) {
      const auto found = std::ranges::find(model.assets, name, &pk::AssetInfo::name);
      REQUIRE(found != model.assets.end());
      return pk::ReadAssetFile<pk::MaterialAsset>(database.GetCompiledDirectory(), found->id);
   };
   const auto countTextures = [](const pk::AssetSource& model) {
      return std::ranges::count(model.assets, pk::AssetType::Texture, &pk::AssetInfo::type);
   };

   CHECK(database.CompileStale(jobs).failedCount == 0);
   for (const pk::AssetSource* model : models) {
      // Brick.tga is sRGB, as a base color needs, so both models use its texture.
      CHECK(readMaterial(*model, "Brick").baseColorTexture == brick->id);
      // Brick_Normal.tga is guessed to be linear, so each model has a copy of its own.
      REQUIRE(countTextures(*model) == 1);
      const pk::AssetId copy = readMaterial(*model, "Bumpy").baseColorTexture.value();
      CHECK(copy != bumpy->id);
      CHECK(database.FindAsset(copy)->sourceId == model->id);
      CHECK(pk::ReadAssetFile<pk::TextureAsset>(database.GetCompiledDirectory(), copy).colorSpace == pk::ColorSpace::Srgb);
   }

   // Correcting the image's settings recompiles the models that use it, which then share it,
   // and their copies go.
   const pk::AssetId firstCopy = readMaterial(*models[0], "Bumpy").baseColorTexture.value();
   database.SetImportSettings(bumpy->id, pk::TextureImportSettings{.colorSpace = pk::ColorSpace::Srgb});
   database.Refresh();
   brick = findSource("Brick.tga");
   bumpy = findSource("Brick_Normal.tga");
   models = {findSource("First.gltf"), findSource("Second.gltf")};
   CHECK(models[0]->state == pk::AssetSourceState::Stale);
   CHECK(models[1]->state == pk::AssetSourceState::Stale);
   CHECK(brick->state == pk::AssetSourceState::Compiled);
   const pk::CompileResult result = database.CompileStale(jobs);
   CHECK(result.compiledCount == 3);
   CHECK(result.failedCount == 0);
   for (const pk::AssetSource* model : models) {
      CHECK(countTextures(*model) == 0);
      CHECK(readMaterial(*model, "Bumpy").baseColorTexture == bumpy->id);
   }
   CHECK(std::ranges::contains(result.changedAssets, firstCopy));
   CHECK(!std::filesystem::exists(pk::GetCompiledAssetPath(database.GetCompiledDirectory(), firstCopy)));
}


TEST_CASE("Animation graph files compile into animation graph assets, or report their errors", "[asset][database][animation]") {
   // No workers: the imports run on the test's thread, in order.
   pk::JobPool jobs;
   const TestProject project("DatabaseGraph");
   const std::filesystem::path graphs = project.directory.GetPath() / "Assets" / "Graphs";
   std::filesystem::create_directories(graphs);

   pk::NodeRegistry registry;
   pk::RegisterAnimationNodes(registry);
   pk::Graph graph{std::string(pk::AnimationGraphKind)};
   const pk::NodeId play = pk::CreateNode(graph, registry, pk::PlayClipNodeType);
   const pk::NodeId output = pk::CreateNode(graph, registry, pk::OutputPoseNodeType);
   pk::CreateLink(graph, registry, {play, "pose"}, {output, "pose"});
   // No clip chosen yet: an error.
   pk::SaveGraph(graph, registry, graphs / "Walk.pkgraph");

   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   const auto findGraph = [&]() -> const pk::AssetSource* {
      for (const pk::AssetSource& source : database.GetSources()) {
         if (source.importer == pk::AssetImporter::Graph) {
            return &source;
         }
      }
      return nullptr;
   };
   REQUIRE(findGraph() != nullptr);
   CHECK(database.CompileStale(jobs).failedCount == 1);
   CHECK(findGraph()->state == pk::AssetSourceState::Failed);
   CHECK(findGraph()->error.find("Choose a clip") != std::string::npos);

   const pk::AssetId clip{.High = 5, .Low = 6};
   std::any_cast<pk::PlayClipNode&>(graph.FindNode(play)->properties).Clip = clip;
   const pk::AssetId skeleton{.High = 7, .Low = 8};
   graph.GetProperties() = pk::AnimationGraphProperties{.Skeleton = skeleton};
   pk::SaveGraph(graph, registry, graphs / "Walk.pkgraph");
   Touch(graphs / "Walk.pkgraph");
   database.Refresh();
   CHECK(database.CompileStale(jobs).compiledCount == 1);
   const pk::AssetSource& source = *findGraph();
   CHECK(source.state == pk::AssetSourceState::Compiled);
   REQUIRE(source.assets.size() == 1);
   CHECK(source.assets[0].id == source.id);
   CHECK(source.assets[0].type == pk::AssetType::AnimationGraph);
   CHECK(source.assets[0].name == "Walk");

   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager manager({.directory = database.GetCompiledDirectory()}, backgroundJobs);
   const auto handle = manager.Load<pk::AnimationGraphAsset>(source.id);
   const pk::AnimationGraphAsset& asset = handle.Wait();
   REQUIRE(asset.graph.GetClips().size() == 1);
   CHECK(asset.graph.GetClips()[0] == clip);
   // The skeleton the graph is authored against, for its joint names to be found on other rigs.
   CHECK(asset.skeleton == skeleton);
}


TEST_CASE("A .meta file for a different kind of source is reported and left alone", "[asset][database]") {
   const TestProject project("DatabaseWrongImporter");
   const std::filesystem::path panorama = project.GetModels() / "Sky.hdr";
   WritePanorama(panorama);
   const std::string meta = R"({"format": "Pikzel Meta", "version": 1, "id": "3fa2c0ffee0123456789abcdef0123e1", "importer": "gltf"})";
   WriteText(project.GetModels() / "Sky.hdr.meta", meta);
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   for (const pk::AssetSource& source : database.GetSources()) {
      CHECK(source.path.filename() != "Sky.hdr");
   }
   CHECK(ReadText(project.GetModels() / "Sky.hdr.meta") == meta);
}


TEST_CASE("Creating a project makes an empty Assets folder, and only in an empty place", "[asset][database]") {
   const TemporaryDirectory directory("DatabaseCreateProject");

   const std::filesystem::path project = directory.GetPath() / "Nested" / "Game";
   CHECK_FALSE(pk::AssetDatabase::IsProjectDirectory(project));
   pk::AssetDatabase::CreateProject(project);
   CHECK(pk::AssetDatabase::IsProjectDirectory(project));
   CHECK(std::filesystem::is_empty(project / "Assets"));
   CHECK(ReadText(project / "AGENTS.md").starts_with("# AGENTS.md\n"));

   // An existing project, or any folder with files in it, is refused.
   CHECK_THROWS(pk::AssetDatabase::CreateProject(project));
   const std::filesystem::path occupied = directory.GetPath() / "Occupied";
   WriteText(occupied / "Notes.txt", "Mine");
   CHECK_THROWS(pk::AssetDatabase::CreateProject(occupied));
   CHECK_FALSE(pk::AssetDatabase::IsProjectDirectory(occupied));

   // An empty folder is fine.
   const std::filesystem::path empty = directory.GetPath() / "Empty";
   std::filesystem::create_directories(empty);
   pk::AssetDatabase::CreateProject(empty);
   CHECK(pk::AssetDatabase::IsProjectDirectory(empty));

   // And the new project opens.
   pk::AssetDatabase database(project);
   database.Refresh();
   CHECK(database.GetSources().empty());
}


TEST_CASE("Additive clip settings are saved in the .meta file", "[asset][database][animation]") {
   const TestProject project("DatabaseAdditive");
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   const pk::AssetId id = database.GetSources()[0].id;

   pk::ModelImportSettings settings;
   settings.clips["Lean"].additive = pk::AdditiveSettings{.reference = pk::AdditiveReference::ClipFrame, .clip = "Idle", .time = 0.5f};
   settings.clips["Breathe"].additive = pk::AdditiveSettings{};
   database.SetImportSettings(id, settings);

   const std::string meta = ReadText(project.GetModels() / "Triangle.gltf.meta");
   CHECK(meta.find(R"("reference": "frame")") != std::string::npos);
   CHECK(meta.find(R"("reference": "rest")") != std::string::npos);

   pk::AssetDatabase reopened(project.directory.GetPath());
   reopened.Refresh();
   CHECK(reopened.GetSources()[0].settings == settings);
}


TEST_CASE("Bone mask files compile into bone mask assets, or report their errors", "[asset][database][animation]") {
   // No workers: the imports run on the test's thread, in order.
   pk::JobPool jobs;
   const TestProject project("DatabaseMask");
   const std::filesystem::path path = project.directory.GetPath() / "Assets" / "Upper Body.pkmask";
   const pk::AssetId skeleton{.High = 7, .Low = 8};
   pk::SaveBoneMaskSource(path, {.skeleton = skeleton, .mask = {.weights = {{"Spine", 0.5f}, {"LeftArm", 1.0f}}}});

   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   const auto findMask = [&]() -> const pk::AssetSource* {
      const auto source = std::ranges::find(database.GetSources(), pk::AssetImporter::Mask, &pk::AssetSource::importer);
      return source != database.GetSources().end() ? &*source : nullptr;
   };
   REQUIRE(findMask() != nullptr);
   database.CompileStale(jobs);
   const pk::AssetSource& source = *findMask();
   CHECK(source.state == pk::AssetSourceState::Compiled);
   REQUIRE(source.assets.size() == 1);
   CHECK(source.assets[0].id == source.id);
   CHECK(source.assets[0].type == pk::AssetType::BoneMask);

   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager manager({.directory = database.GetCompiledDirectory()}, backgroundJobs);
   const auto handle = manager.Load<pk::BoneMaskAsset>(source.id);
   const pk::BoneMaskAsset& asset = handle.Wait();
   CHECK(asset.name == "Upper Body");
   CHECK(asset.skeleton == skeleton);
   CHECK(asset.mask.weights.at("Spine") == 0.5f);

   // A weight out of range fails to compile.
   WriteText(path, R"({"format": "Pikzel Bone Mask", "version": 1, "skeleton": "", "weights": {"Spine": 2}})");
   Touch(path);
   database.Refresh();
   CHECK(database.CompileStale(jobs).failedCount == 1);
   CHECK(findMask()->state == pk::AssetSourceState::Failed);
}


TEST_CASE("Ragdoll files compile into ragdoll assets, or report their errors", "[asset][database][ragdoll]") {
   // No workers: the imports run on the test's thread, in order.
   pk::JobPool jobs;
   const TestProject project("DatabaseRagdoll");
   const std::filesystem::path path = project.directory.GetPath() / "Assets" / "Humanoid.pkragdoll";
   pk::RagdollSource ragdoll{.skeleton = {.High = 7, .Low = 8}};
   ragdoll.ragdoll.bones.push_back({.joint = "Hips"});
   ragdoll.ragdoll.bones.push_back({.joint = "LeftUpLeg", .parent = "Hips", .constraint = {.coneAngle = 0.8f}});
   pk::SaveRagdollSource(path, ragdoll);

   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   const auto findRagdoll = [&]() -> const pk::AssetSource* {
      const auto source = std::ranges::find(database.GetSources(), pk::AssetImporter::Ragdoll, &pk::AssetSource::importer);
      return source != database.GetSources().end() ? &*source : nullptr;
   };
   REQUIRE(findRagdoll() != nullptr);
   database.CompileStale(jobs);
   const pk::AssetSource& source = *findRagdoll();
   CHECK(source.state == pk::AssetSourceState::Compiled);
   REQUIRE(source.assets.size() == 1);
   CHECK(source.assets[0].id == source.id);
   CHECK(source.assets[0].type == pk::AssetType::Ragdoll);

   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager manager({.directory = database.GetCompiledDirectory()}, backgroundJobs);
   const auto handle = manager.Load<pk::RagdollAsset>(source.id);
   const pk::RagdollAsset& asset = handle.Wait();
   CHECK(asset.name == "Humanoid");
   CHECK(asset.skeleton == ragdoll.skeleton);
   CHECK(asset.ragdoll == ragdoll.ragdoll);

   // A parent that is not a bone fails to compile.
   WriteText(path, R"({"format": "Pikzel Ragdoll", "version": 1, "bones": [{"name": "Hips"}, {"name": "Head", "parent": "Neck", "constraint": {"kind": "ball"}}]})");
   Touch(path);
   database.Refresh();
   CHECK(database.CompileStale(jobs).failedCount == 1);
   CHECK(findRagdoll()->state == pk::AssetSourceState::Failed);
}


TEST_CASE("Material files compile into material assets named after the file, or report their errors", "[asset][database][material]") {
   // No workers: the imports run on the test's thread, in order.
   pk::JobPool jobs;
   const TestProject project("DatabaseMaterial");
   const std::filesystem::path path = project.directory.GetPath() / "Assets" / "Red Plastic.pkmat";
   pk::MaterialAsset material = pk::CreateNewMaterial();
   material.baseColor = {0.8f, 0.1f, 0.1f};
   pk::SaveMaterialSource(path, material);

   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   const auto findMaterial = [&]() -> const pk::AssetSource* {
      const auto source = std::ranges::find(database.GetSources(), pk::AssetImporter::Material, &pk::AssetSource::importer);
      return source != database.GetSources().end() ? &*source : nullptr;
   };
   REQUIRE(findMaterial() != nullptr);
   database.CompileStale(jobs);
   const pk::AssetSource& source = *findMaterial();
   CHECK(source.state == pk::AssetSourceState::Compiled);
   REQUIRE(source.assets.size() == 1);
   CHECK(source.assets[0].id == source.id);
   CHECK(source.assets[0].type == pk::AssetType::Material);

   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager manager({.directory = database.GetCompiledDirectory()}, backgroundJobs);
   const auto handle = manager.Load<pk::MaterialAsset>(source.id);
   material.name = "Red Plastic";
   CHECK(handle.Wait() == material);

   WriteText(path, R"({"format": "Pikzel Material", "version": 2, "specular_roughness": 2})");
   Touch(path);
   database.Refresh();
   CHECK(database.CompileStale(jobs).failedCount == 1);
   CHECK(findMaterial()->state == pk::AssetSourceState::Failed);
}


TEST_CASE("Compiling on any number of threads gives the same results, records and log", "[asset][database][jobs]") {
   // Several models, each of whose imports logs a warning (settings for a clip it does not
   // have), one that fails, and a panorama, so that imports running at once would interleave
   // their messages if they were not held back.
   const TestProject project("DatabaseParallel");
   const std::filesystem::path assets = project.directory.GetPath() / "Assets";
   for (const char* folder : {"A", "B", "C", "D", "E", "F", "G", "H"}) {
      WriteTriangle(assets / folder);
   }
   WriteTriangle(assets / "Broken");
   std::filesystem::remove(assets / "Broken" / "Triangle.bin");
   WritePanorama(assets / "Sky.hdr");

   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   for (const pk::AssetSource& source : database.GetSources()) {
      if (pk::IsModelImporter(source.importer)) {
         pk::ModelImportSettings settings;
         settings.clips["Missing"] = {};
         database.SetImportSettings(source.id, settings);
      }
   }

   struct Run {
      pk::CompileResult result;
      std::vector<std::string> messages;
      std::vector<std::string> records;
   };
   const auto compile = [&](const uint32_t threadCount) {
      pk::JobPool jobs({.name = "Compile worker", .threadCount = threadCount});
      const auto sink = std::make_shared<spdlog::sinks::ringbuffer_sink_mt>(256);
      sink->set_pattern("%l %v");
      spdlog::logger& logger = pk::Log::GetCoreLogger();
      logger.sinks().push_back(sink);
      Run run{.result = database.CompileAll(jobs)};
      logger.sinks().pop_back();

      // The glTF importer logs how long it took, which varies.
      const std::regex duration("in [0-9.]+ ms");
      for (const std::string& message : sink->last_formatted()) {
         run.messages.push_back(std::regex_replace(message, duration, "in ? ms"));
      }
      for (const pk::AssetSource& source : database.GetSources()) {
         run.records.push_back(ReadText(project.directory.GetPath() / "Library" / "Imports" / std::format("{}.json", source.id)));
      }
      return run;
   };

   const Run serial = compile(0);
   CHECK(serial.result.compiledCount == 10);
   CHECK(serial.result.failedCount == 1);
   CHECK(std::ranges::count_if(serial.messages, [](const std::string& message) {
            return message.contains("no clip of that name");
         }) == 9);
   for (const uint32_t threadCount : {1u, 4u, 8u}) {
      CAPTURE(threadCount);
      const Run parallel = compile(threadCount);
      CHECK(parallel.result.compiledCount == serial.result.compiledCount);
      CHECK(parallel.result.failedCount == serial.result.failedCount);
      CHECK(parallel.result.changedAssets == serial.result.changedAssets);
      CHECK(parallel.messages == serial.messages);
      CHECK(parallel.records == serial.records);
   }
}


TEST_CASE("A compile started in the background, and collected once done, matches a blocking one", "[asset][database][jobs]") {
   const TestProject project("DatabaseBackground");
   const std::filesystem::path assets = project.directory.GetPath() / "Assets";
   for (const char* folder : {"A", "B", "C", "D"}) {
      WriteTriangle(assets / folder);
   }
   WriteTriangle(assets / "Broken");
   std::filesystem::remove(assets / "Broken" / "Triangle.bin");
   WritePanorama(assets / "Sky.hdr");

   pk::JobPool jobs({.name = "Background worker", .threadCount = 2});
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   const auto readRecords = [&] {
      std::vector<std::string> records;
      for (const pk::AssetSource& source : database.GetSources()) {
         records.push_back(ReadText(project.directory.GetPath() / "Library" / "Imports" / std::format("{}.json", source.id)));
      }
      return records;
   };
   database.StartCompileAll(jobs);
   CHECK(database.IsCompiling());
   CHECK(database.IsCompiling(database.GetSources().front().id));
   CHECK_FALSE(database.IsCompiling(pk::GenerateGuid()));
   CHECK(database.GetCompileProgress().sourceCount == 7);
   // As the editor does between frames. Nothing is committed until every import is done.
   std::optional<pk::CompileResult> background;
   bool isUntouched = true;
   while (!(background = database.FinishCompile())) {
      isUntouched = isUntouched && std::ranges::all_of(database.GetSources(), [](const pk::AssetSource& source) {
                       return source.state == pk::AssetSourceState::Stale;
                    });
      std::this_thread::yield();
   }
   CHECK(isUntouched);
   const std::vector<std::string> backgroundRecords = readRecords();

   const pk::CompileResult blocking = database.CompileAll(jobs);
   CHECK_FALSE(database.IsCompiling());
   CHECK(database.GetCompileProgress().sourceCount == 0);
   CHECK(background->compiledCount == blocking.compiledCount);
   CHECK(background->failedCount == blocking.failedCount);
   CHECK(background->failedCount == 1);
   CHECK(background->changedAssets == blocking.changedAssets);
   CHECK(readRecords() == backgroundRecords);
   // Collected: nothing more to finish.
   CHECK_FALSE(database.FinishCompile());
   CHECK(database.WaitForCompile().compiledCount == 0);

   SECTION("only the sources asked for, in the database's order") {
      std::vector<pk::AssetId> wanted;
      for (const pk::AssetSource& source : database.GetSources() | std::views::reverse | std::views::take(2)) {
         wanted.push_back(source.id);
      }
      wanted.push_back(pk::GenerateGuid());
      database.StartCompile(wanted, jobs);
      CHECK(database.GetCompileProgress().sourceCount == 2);
      const pk::CompileResult result = database.WaitForCompile();
      CHECK(result.compiledCount + result.failedCount == 2);
      CHECK(database.GetCompileProgress().sourceCount == 0);
   }

   SECTION("with a pool of no workers, the imports run before it returns") {
      pk::JobPool noWorkers;
      database.StartCompileAll(noWorkers);
      CHECK(database.GetCompileProgress().importedCount == 7);
      const std::optional<pk::CompileResult> result = database.FinishCompile();
      REQUIRE(result);
      CHECK(result->changedAssets == blocking.changedAssets);
   }
}


TEST_CASE("Sources being compiled in the background cannot have their settings changed", "[asset][database][jobs]") {
   const TestProject project("DatabaseCompileEdits");
   WriteTriangle(project.directory.GetPath() / "Assets" / "Other");
   pk::JobPool jobs({.name = "Background worker", .threadCount = 1});
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   REQUIRE(database.GetSources().size() == 2);
   const pk::AssetId compiling = database.GetSources()[0].id;
   const pk::AssetId other = database.GetSources()[1].id;

   WorkerBlocker blocker(jobs);
   database.StartCompile(std::span(&compiling, 1), jobs);
   REQUIRE(database.IsCompiling(compiling));
   CHECK_FALSE(database.FinishCompile());

   pk::ModelImportSettings settings;
   settings.scale = 2.0f;
   CHECK_THROWS_AS(database.SetImportSettings(compiling, settings), std::runtime_error);
   CHECK(database.FindSource(compiling)->settings.scale == 1.0f);
   // A source not in the compile is left free to edit, and is compiled next.
   database.SetImportSettings(other, settings);
   CHECK(database.FindSource(other)->state == pk::AssetSourceState::Stale);

   blocker.Release();
   const pk::CompileResult result = database.WaitForCompile();
   CHECK(result.compiledCount == 1);
   CHECK(database.FindSource(compiling)->state == pk::AssetSourceState::Compiled);
   CHECK(database.FindSource(other)->settings.scale == 2.0f);
   database.SetImportSettings(compiling, settings);
   CHECK(database.CompileStale(jobs).compiledCount == 2);
}


TEST_CASE("A database destroyed mid-compile stops it without hanging or committing", "[asset][database][jobs]") {
   const TestProject project("DatabaseCompileShutdown");
   const std::filesystem::path assets = project.directory.GetPath() / "Assets";
   for (const char* folder : {"A", "B", "C", "D", "E", "F"}) {
      WriteTriangle(assets / folder);
   }
   const std::filesystem::path imports = project.directory.GetPath() / "Library" / "Imports";
   const auto countRecords = [&] {
      return std::filesystem::exists(imports) ? std::distance(std::filesystem::directory_iterator(imports), std::filesystem::directory_iterator()) : 0;
   };

   SECTION("with its imports still queued") {
      pk::JobPool jobs({.name = "Background worker", .threadCount = 1});
      WorkerBlocker blocker(jobs);
      {
         pk::AssetDatabase database(project.directory.GetPath());
         database.Refresh();
         database.StartCompileStale(jobs);
         CHECK(database.GetCompileProgress().sourceCount == 7);
      }
      // The destructor returned with the worker still blocked: the queued imports were skipped.
      CHECK(countRecords() == 0);
      const std::filesystem::path compiled = project.directory.GetPath() / "Library" / "Assets";
      CHECK((!std::filesystem::exists(compiled) || std::ranges::none_of(std::filesystem::recursive_directory_iterator(compiled), [](const std::filesystem::directory_entry& entry) {
         return entry.is_regular_file();
      })));
   }

   SECTION("with its imports running") {
      pk::JobPool jobs({.name = "Background worker", .threadCount = 4});
      {
         pk::AssetDatabase database(project.directory.GetPath());
         database.Refresh();
         database.StartCompileStale(jobs);
      }
      // However far the imports got, none was committed.
      CHECK(countRecords() == 0);
   }

   // Every source is still stale, and compiles as normal.
   pk::JobPool jobs({.name = "Background worker", .threadCount = 2});
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   CHECK(std::ranges::all_of(database.GetSources(), [](const pk::AssetSource& source) {
      return source.state == pk::AssetSourceState::Stale;
   }));
   CHECK(database.CompileStale(jobs).compiledCount == 7);
}


TEST_CASE("Font files compile into font assets", "[asset][database][ui]") {
   pk::JobPool jobs;
   const TestProject project("DatabaseFont");
   const std::filesystem::path fonts = project.directory.GetPath() / "Assets" / "Fonts";
   std::filesystem::create_directories(fonts);
   std::filesystem::copy_file(std::filesystem::path(PKZL_SOURCE_DIRECTORY) / "src/Pikzel/Resources/Fonts/NotoSans-Regular.ttf", fonts / "Title.ttf");
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();

   const pk::AssetSource* source = nullptr;
   for (const pk::AssetSource& candidate : database.GetSources()) {
      if (candidate.path.extension() == ".ttf") {
         source = &candidate;
      }
   }
   REQUIRE(source != nullptr);
   CHECK(source->importer == pk::AssetImporter::Font);
   CHECK(ReadText(fonts / "Title.ttf.meta").find(R"("importer": "font")") != std::string::npos);

   const pk::CompileResult result = database.CompileStale(jobs);
   CHECK(result.failedCount == 0);
   REQUIRE(source->assets.size() == 1);
   CHECK(source->assets[0].id == source->id);
   CHECK(source->assets[0].type == pk::AssetType::Font);
   CHECK(source->assets[0].name == "Title");

   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 1});
   pk::AssetManager manager({.directory = database.GetCompiledDirectory()}, backgroundJobs);
   const auto handle = manager.Load<pk::FontAsset>(source->id);
   const pk::FontAsset& font = handle.Wait();
   CHECK(font.font.GetGlyph(U'A').codepoint == U'A');
   CHECK(font.font.atlasMipCount > 1);
}


TEST_CASE("Import settings holding numbers JSON cannot hold are saved as ones that read back", "[asset][database]") {
   const TestProject project("DatabaseNonFinite");
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();
   pk::ModelImportSettings settings;
   settings.scale = std::numeric_limits<float>::infinity();
   settings.clips["Walk"].events = {{.name = "FootDown", .time = std::numeric_limits<float>::quiet_NaN()}, {.name = "FootUp", .time = 0.5f}};
   database.SetImportSettings(database.GetSources()[0].id, settings);

   pk::AssetDatabase reopened(project.directory.GetPath());
   reopened.Refresh();
   settings.scale = std::numeric_limits<float>::max();
   settings.clips["Walk"].events[0].time = 0.0f;
   CHECK(reopened.GetSources()[0].settings == settings);
}
