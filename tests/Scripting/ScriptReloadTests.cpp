#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Scene/World.h"
#include "Pikzel/Scripting/ScriptBuilder.h"
#include "Pikzel/Scripting/ScriptHost.h"
#include "Pikzel/Scripting/ScriptSystem.h"

#include "Scripting/ScriptTestUtils.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_vector.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// Hot reload: the ReloadScripts assembly built twice by CMake, before an edit
// (tests/Scripting/ReloadScripts/V1) and after (V2), reloaded one in place of the other while
// scripts run. The scripts log what runs, with their version, which the tests capture. See "Hot
// reload" in docs/Scripting.md.

using namespace Pikzel;
using Catch::Matchers::Equals;

namespace {

std::filesystem::path
GetReloadScriptsPath(const std::string_view version) {
   return Filesystem::GetExecutableDirectory() / "TestScripts" / std::format("Reload{}", version) / "ReloadScripts.dll";
}


// A world playing, with the first version of the scripts loaded.
struct ReloadFixture {
   ScriptHost host;
   TemporaryDirectory directory{"ScriptReloadTests"};
   JobPool backgroundJobs{{.name = "Background worker", .threadCount = 2}};
   AssetManager assets{{.directory = directory.GetPath()}, backgroundJobs};
   JobPool jobs;
   World world{assets, jobs, {}};
   ScriptSystem* scripts = nullptr;

   ReloadFixture() {
      REQUIRE(host.LoadGameAssembly(GetReloadScriptsPath("V1")));
      auto system = std::make_unique<ScriptSystem>(host, GetScriptTestComponents(), assets);
      scripts = system.get();
      world.AddGameplaySystem(std::move(system));
   }

   Entity AddScripted(const std::string& name, const std::string& className) {
      const Entity entity = world.GetScene().CreateEntity(name);
      world.GetScene().Add<Script>(entity, Script{.ClassName = className});
      return entity;
   }

   void Frame() {
      world.Update({}, 1.0f / 60.0f);
   }

   ScriptLoadResult Reload(const std::string_view version) {
      const std::optional<ScriptLoadResult> result = scripts->ReloadScripts(GetReloadScriptsPath(version));
      REQUIRE(result);
      return *result;
   }
};


// A script project in a temporary directory, laid out as a game's is, for ScriptBuilder to
// build: Scripts/Game.csproj, with its build in Library/Scripts (see ScriptProject.h).
constexpr std::string_view ProjectFileText = R"xml(<Project>
   <PropertyGroup>
      <PikzelLibraryDirectory>$(MSBuildProjectDirectory)/../Library/Scripts</PikzelLibraryDirectory>
      <BaseIntermediateOutputPath>$(PikzelLibraryDirectory)/obj/</BaseIntermediateOutputPath>
      <BaseOutputPath>$(PikzelLibraryDirectory)/bin/</BaseOutputPath>
      <AppendTargetFrameworkToOutputPath>false</AppendTargetFrameworkToOutputPath>
   </PropertyGroup>
   <Import Project="Sdk.props" Sdk="Microsoft.NET.Sdk" />
   <Import Project="$(PikzelLibraryDirectory)/Pikzel.props" />
   <PropertyGroup>
      <TargetFramework>net10.0</TargetFramework>
      <Nullable>enable</Nullable>
   </PropertyGroup>
   <ItemGroup>
      <Reference Include="Pikzel.Managed">
         <HintPath>$(PikzelManagedDirectory)/Pikzel.Managed.dll</HintPath>
         <Private>false</Private>
      </Reference>
   </ItemGroup>
   <Import Project="Sdk.targets" Sdk="Microsoft.NET.Sdk" />
</Project>
)xml";


constexpr std::string_view GoodScriptText = R"cs(namespace Game {
public class Built : Pikzel.Script {
   protected override void OnUpdate(float deltaTime) => Pikzel.Log.Info("Built OnUpdate");
}
}
)cs";


// Line 3 is missing its semicolon.
constexpr std::string_view BrokenScriptText = R"cs(namespace Game {
public class Built : Pikzel.Script {
   protected override void OnUpdate(float deltaTime) => Pikzel.Log.Info("Broken OnUpdate")
}
}
)cs";


void
WriteFile(const std::filesystem::path& path, const std::string_view text) {
   std::filesystem::create_directories(path.parent_path());
   std::ofstream file(path, std::ios::binary);
   file << text;
   REQUIRE(file);
}


// Polls until the builder reports a change, or a few seconds have passed.
bool
WaitForChange(ScriptBuilder& builder) {
   const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
   while (std::chrono::steady_clock::now() < deadline) {
      if (builder.PollForChanges()) {
         return true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
   }
   return false;
}

}


TEST_CASE("Hot reload swaps the scripts' behaviour, without destroying or creating them", "[Scripting][Reload]") {
   ReloadFixture fixture;
   LogCapture capture;
   fixture.AddScripted("Cube", "Tests.Reload.Greeter");
   fixture.Frame();
   CHECK_THAT(capture.GetMessages("Greeter"), Equals(std::vector<std::string>{"Greeter v1 OnCreate Cube", "Greeter v1 OnUpdate Cube"}));

   capture.Clear();
   const ScriptLoadResult result = fixture.Reload("V2");
   CHECK(result.restoredCount == 1);
   CHECK(result.createdCount == 0);
   CHECK(result.failedCount == 0);
   // The old instance is told it is going, and the new one that it has arrived: no OnDestroy, no
   // OnCreate.
   CHECK_THAT(capture.GetMessages("Greeter"), Equals(std::vector<std::string>{"Greeter v1 OnBeforeReload Cube", "Greeter v2 OnAfterReload Cube"}));

   capture.Clear();
   fixture.Frame();
   CHECK_THAT(capture.GetMessages("Greeter"), Equals(std::vector<std::string>{"Greeter v2 OnUpdate Cube"}));
   // The update was the only call, so the system still thinks of it as the same instance.
   CHECK(fixture.scripts->GetStatistics().createdCount == 0);
   CHECK(fixture.scripts->GetStatistics().destroyedCount == 0);
}


TEST_CASE("Hot reload carries fields over by name and type", "[Scripting][Reload]") {
   ReloadFixture fixture;
   LogCapture capture;
   fixture.AddScripted("Thing", "Tests.Reload.Stateful");
   for (int frame = 0; frame < 3; ++frame) {
      fixture.Frame();
   }

   capture.Clear();
   CHECK(fixture.Reload("V2").restoredCount == 1);
   const std::vector<std::string> messages = capture.GetMessages("Stateful v2");
   REQUIRE(messages.size() == 2);
   // Every supported type, public or private, keeps its value, the entity, and the engine's views
   // of it, included.
   CHECK(messages[0] == "Stateful v2 Flag=True Count=3 Unsigned=4000000000 Long=-9000000000 Big=18000000000000000000 Speed=7.5 Precise=0.1 Label=changed Size=(1.5,2.5) Offset=(1,2,3) Color=(0.25,0.5,0.75,1) TurnY=0.2474 Mood=Angry Self=True Character=True NaN=True");
   // A list keeps its elements (v1 added one; v2's initialiser has two). A field whose type
   // changed, and a new one, take their initial values, as do readonly, [NonSerialized], static
   // and unsupported fields. A removed field is ignored.
   CHECK(messages[1] == "Stateful v2 Changed=0.5 Added=42 ReadOnly=2 NotSaved=0 Items=1 Friend=null Static=0");
}


TEST_CASE("Fields hot reload cannot carry are reported once", "[Scripting][Reload]") {
   ReloadFixture fixture;
   LogCapture capture;
   fixture.AddScripted("Holder", "Tests.Reload.Holder");
   fixture.Frame();

   fixture.Reload("V2");
   // A script reference as a warning, as the rules say not to keep one.
   CHECK(capture.GetMessages("Tests.Reload.Holder.Friend holds a script, which hot reload cannot carry over").size() == 1);
   CHECK(capture.GetMessages("Tests.Reload.Holder.Numbers (Int32[][]) is not carried over by hot reload").size() == 1);
   fixture.Reload("V1");
   CHECK(capture.GetMessages("Tests.Reload.Holder.").size() == 2);
}


TEST_CASE("Hot reload frees the old assembly", "[Scripting][Reload]") {
   ReloadFixture fixture;
   LogCapture capture;
   fixture.AddScripted("Cube", "Tests.Reload.Greeter");
   fixture.AddScripted("Stateful", "Tests.Reload.Stateful");
   // A script that threw: its exception, and its stack trace into the old code, must not keep the
   // old assembly alive either.
   fixture.AddScripted("Thrower", "Tests.Reload.Thrower");
   // A script that stops its own timer in OnBeforeReload.
   fixture.AddScripted("Tidy", "Tests.Reload.Tidy");
   fixture.Frame();
   fixture.Frame();
   REQUIRE(capture.Contains("Thrower v1 fails"));

   capture.Clear();
   const ScriptLoadResult result = fixture.Reload("V2");
   CHECK(result.isPreviousUnloaded == 1);
   CHECK(result.collectionCount > 0);
   CHECK(result.liveContextCount == 1);
   CHECK_FALSE(capture.Contains("did not unload"));
   // An instance disabled by an exception has no state worth keeping: it starts again, new.
   CHECK(result.createdCount == 1);
   CHECK(result.restoredCount == 3);
   CHECK(capture.Contains("Thrower v2 OnCreate"));
   fixture.Frame();
   CHECK(capture.Contains("Thrower v2 OnUpdate"));
}


TEST_CASE("Hot reload frees an assembly whose types were saved", "[Scripting][Reload][SaveData]") {
   ReloadFixture fixture;
   REQUIRE(fixture.host.SetSaveDirectory(fixture.directory.GetPath() / "Saves"));
   LogCapture capture;
   fixture.AddScripted("Saver", "Tests.Reload.Saver");
   fixture.Frame();
   REQUIRE(capture.Contains("Saver v1 loaded 7"));

   const ScriptLoadResult result = fixture.Reload("V2");
   CHECK(result.isPreviousUnloaded == 1);
   CHECK(result.liveContextCount == 1);
   CHECK_FALSE(capture.Contains("did not unload"));
}


TEST_CASE("A script that keeps the old assembly alive is reported", "[Scripting][Reload]") {
   ReloadFixture fixture;
   LogCapture capture;
   fixture.AddScripted("Leaky", "Tests.Reload.Leaky");
   fixture.Frame();

   const ScriptLoadResult result = fixture.Reload("V2");
   CHECK(result.isPreviousUnloaded == 0);
   CHECK(result.liveContextCount == 2);
   CHECK(capture.Contains("did not unload"));
   CHECK(capture.Contains("a thread, Task or timer a script started"));

   // Once the timer has fired, nothing holds it, and the next reload's collections free it along
   // with the context it replaces.
   std::this_thread::sleep_for(std::chrono::milliseconds(1500));
   const ScriptLoadResult next = fixture.Reload("V1");
   CHECK(next.isPreviousUnloaded == 1);
   CHECK(next.liveContextCount == 1);
}


TEST_CASE("Hot reload in edit mode updates the script classes", "[Scripting][Reload]") {
   ReloadFixture fixture;
   fixture.world.SetSimulating(false);
   fixture.AddScripted("Cube", "Tests.Reload.Greeter");
   fixture.Frame();
   CHECK(std::ranges::contains(fixture.host.GetScriptClasses(), "Tests.Reload.Doomed"));

   const ScriptLoadResult result = fixture.Reload("V2");
   CHECK(result.restoredCount == 0);
   CHECK(result.createdCount == 0);
   CHECK(result.isPreviousUnloaded == 1);
   const auto& classes = fixture.host.GetScriptClasses();
   CHECK(std::ranges::is_sorted(classes));
   CHECK(std::ranges::contains(classes, "Tests.Reload.Added"));
   CHECK_FALSE(std::ranges::contains(classes, "Tests.Reload.Doomed"));
}


TEST_CASE("A script whose class was deleted stops, and starts again when it is back", "[Scripting][Reload]") {
   ReloadFixture fixture;
   LogCapture capture;
   const Entity doomed = fixture.AddScripted("Doomed", "Tests.Reload.Doomed");
   fixture.AddScripted("Cube", "Tests.Reload.Greeter");
   fixture.Frame();

   capture.Clear();
   const ScriptLoadResult result = fixture.Reload("V2");
   CHECK(result.missingCount == 1);
   CHECK(result.restoredCount == 1);
   CHECK(capture.Contains("has script class 'Tests.Reload.Doomed', which the rebuilt scripts do not have"));
   // The component keeps naming the class, for the editor to show as missing.
   CHECK(fixture.world.GetScene().Get<Script>(doomed).ClassName == "Tests.Reload.Doomed");

   capture.Clear();
   fixture.Frame();
   fixture.Frame();
   CHECK(capture.GetMessages("Doomed v").empty());
   CHECK(capture.GetMessages("Greeter v2 OnUpdate").size() == 2);

   // The class is back: the entity's script is new, as it had nothing to carry over.
   capture.Clear();
   const ScriptLoadResult restored = fixture.Reload("V1");
   CHECK(restored.missingCount == 0);
   CHECK(restored.createdCount == 1);
   CHECK(capture.Contains("Doomed v1 OnCreate"));
   fixture.Frame();
   CHECK(capture.Contains("Doomed v1 OnUpdate"));
}


TEST_CASE("An exception in OnAfterReload disables only that script", "[Scripting][Reload]") {
   ReloadFixture fixture;
   LogCapture capture;
   fixture.AddScripted("Fragile", "Tests.Reload.Fragile");
   fixture.AddScripted("Cube", "Tests.Reload.Greeter");
   fixture.Frame();

   capture.Clear();
   const ScriptLoadResult result = fixture.Reload("V2");
   CHECK(result.failedCount == 1);
   CHECK(result.restoredCount == 1);
   CHECK(capture.Contains("threw in OnAfterReload, and has been disabled"));

   capture.Clear();
   fixture.Frame();
   CHECK(capture.GetMessages("Fragile v").empty());
   CHECK(capture.Contains("Greeter v2 OnUpdate"));
}


TEST_CASE("An assembly that fails to load leaves the running scripts as they were", "[Scripting][Reload]") {
   ReloadFixture fixture;
   LogCapture capture;
   fixture.AddScripted("Cube", "Tests.Reload.Greeter");
   fixture.Frame();

   capture.Clear();
   CHECK_FALSE(fixture.scripts->ReloadScripts(GetReloadScriptsPath("V1").parent_path() / "Missing.dll"));
   CHECK_FALSE(capture.Contains("OnBeforeReload"));
   CHECK(std::ranges::contains(fixture.host.GetScriptClasses(), "Tests.Reload.Doomed"));
   fixture.Frame();
   CHECK(capture.Contains("Greeter v1 OnUpdate"));
}


TEST_CASE("Repeated reloads do not leak assemblies", "[Scripting][Reload]") {
   ReloadFixture fixture;
   fixture.AddScripted("Cube", "Tests.Reload.Greeter");
   fixture.AddScripted("Stateful", "Tests.Reload.Stateful");
   fixture.AddScripted("Fragile", "Tests.Reload.Fragile");
   fixture.Frame();

   // Each reload frees the one before it, so the number of contexts in memory never grows. (Not
   // simply 1: a context kept alive for a moment by another test's script may still be there.)
   std::optional<int32_t> firstCount;
   for (int cycle = 0; cycle < 20; ++cycle) {
      const ScriptLoadResult result = fixture.Reload(cycle % 2 == 0 ? "V2" : "V1");
      fixture.Frame();
      CHECK(result.isPreviousUnloaded == 1);
      if (!firstCount) {
         firstCount = result.liveContextCount;
      }
      CHECK(result.liveContextCount <= *firstCount);
   }
}


TEST_CASE("The script builder builds in the background, into a copy, and notices changes", "[Scripting][Reload]") {
   const TemporaryDirectory project("ScriptBuilderTests");
   const std::filesystem::path source = project.GetPath() / "Scripts" / "Built.cs";
   WriteFile(project.GetPath() / "Scripts" / "Game.csproj", ProjectFileText);
   WriteFile(source, GoodScriptText);

   ScriptBuilder builder(project.GetPath());
   REQUIRE(builder.HasScripts());
   CHECK(builder.IsBuildNeeded());
   REQUIRE(builder.StartBuild());
   CHECK(builder.IsBuilding());
   const ScriptBuildResult built = builder.WaitForResult();
   CHECK_FALSE(builder.IsBuilding());
   INFO("dotnet build: " << built.output);
   REQUIRE(built.isSuccess);
   CHECK(built.errors.empty());
   CHECK_FALSE(builder.IsBuildNeeded());
   // The copy is loaded, not the build's own output, which the next build replaces.
   CHECK(std::filesystem::exists(built.assemblyPath));
   CHECK(built.assemblyPath.parent_path().parent_path() == builder.GetLibraryDirectory() / "Loaded");
   CHECK(std::filesystem::exists(builder.GetOutputAssemblyPath()));

   ScriptHost host;
   TemporaryDirectory assetDirectory("ScriptBuilderAssets");
   JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   AssetManager assets({.directory = assetDirectory.GetPath()}, backgroundJobs);
   JobPool jobs;
   World world(assets, jobs, {});
   auto system = std::make_unique<ScriptSystem>(host, GetScriptTestComponents(), assets);
   ScriptSystem& scripts = *system;
   world.AddGameplaySystem(std::move(system));
   REQUIRE(scripts.ReloadScripts(built.assemblyPath));
   const Entity entity = world.GetScene().CreateEntity("Built");
   world.GetScene().Add<Script>(entity, Script{.ClassName = "Game.Built"});
   LogCapture capture;
   world.Update({}, 1.0f / 60.0f);
   CHECK(capture.Contains("Built OnUpdate"));

   // An unchanged project reports nothing; a saved file is reported once it has settled.
   CHECK_FALSE(builder.PollForChanges());
   WriteFile(source, BrokenScriptText);
   CHECK(WaitForChange(builder));
   CHECK(builder.IsBuildNeeded());

   // A build that fails gives its errors, as file(line,column), and nothing to load: the scripts
   // running carry on.
   REQUIRE(builder.StartBuild());
   const ScriptBuildResult broken = builder.WaitForResult();
   CHECK_FALSE(broken.isSuccess);
   CHECK(broken.assemblyPath.empty());
   REQUIRE_FALSE(broken.errors.empty());
   CHECK(broken.errors.front().starts_with(Filesystem::ToUtf8(source) + "(3,"));
   CHECK(broken.errors.front().find("error CS1002") != std::string::npos);
   // Not reported again until the sources change again.
   std::this_thread::sleep_for(std::chrono::milliseconds(300));
   CHECK_FALSE(builder.PollForChanges());
   CHECK_FALSE(builder.IsBuildNeeded());

   capture.Clear();
   world.Update({}, 1.0f / 60.0f);
   CHECK(capture.Contains("Built OnUpdate"));
   CHECK_FALSE(capture.Contains("Broken"));

   builder.RemoveUnusedCopies(built.assemblyPath);
   CHECK(std::filesystem::exists(built.assemblyPath));
}
