// PikzelContent: looks at, changes and checks a project's scenes, prefabs, graphs and materials.
//
//    PikzelContent describe [<project>] [<name>...]        what files can hold
//    PikzelContent assets <project> [<text>]               the project's assets, and their ids
//    PikzelContent create <file>                           make a new scene, prefab, graph or material
//    PikzelContent query <file> [<target>...]              what a file holds
//    PikzelContent set <file> <target> <value>             change a value
//    PikzelContent add <file> <target> [<parent or type>]  add an entity or a component, or to a
//                                                          graph a node, a link or an input
//    PikzelContent remove <file> <target>                  remove one, or put a value back to its default
//    PikzelContent edit <file> <script or ->               make many changes, listed in a file
//    PikzelContent validate <project or file>...           look for mistakes
//
//    --build     compile the project's assets and build its scripts first
//
// It is for whoever works on a game's files without the editor: a script, a build machine, or an AI
// agent. The files are JSON and could be edited as text, but then a misspelt field is skipped as the
// scene loads, and a wrong id leads nowhere, without a word. This reads and writes them with the
// engine's own registries and loaders, so that it knows every component, refuses a value that would
// not load, and saves the file as the editor would.
//
// A target says what in the file to look at or change (see FieldPath.h, SceneContent.h,
// GraphContent.h and MaterialContent.h), in the form PikzelRun's --trace uses: "Player:Light.intensity". Assets may be
// given by path rather than by id, and entities by name (see ContentLookup.h).
//
// Results go to standard output and the log to standard error, so that the results can be read by
// another program: a line of JSON for each thing found, or an indented outline of a whole file. It
// exits with 1 if anything asked for could not be done, or validate found an error. A file is only
// saved if every change to it could be made.
//
// Files name assets by id, and which assets there are is known from compiling them, so an asset that
// is new or changed since the project was last compiled may not be found. Likewise the fields of a
// script are those it had when it was last built. --build brings both up to date.
//
// As the editor does, reading a project's assets gives any new source file its .meta file.

#include "Pikzel/AI/AiSystems.h"
#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Asset/PrimitiveMeshes.h"
#include "Pikzel/Asset/ProjectSettings.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Gameplay/GameplaySystems.h"
#include "Pikzel/Graph/Diagnostic.h"
#include "Pikzel/Graph/Graph.h"
#include "Pikzel/Graph/GraphSerializer.h"
#include "Pikzel/Graph/NodeRegistry.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "Pikzel/Scripting/ScriptBuilder.h"
#include "Pikzel/Scripting/ScriptHost.h"
#include "Pikzel/Scripting/ScriptSystem.h"
#include "Pikzel/UI/DefaultFont.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelAssetPipeline/MaterialFile.h"
#include "PikzelAssetPipeline/SceneDependencies.h"
#include "PikzelContent/ContentLookup.h"
#include "PikzelContent/Description.h"
#include "PikzelContent/GraphContent.h"
#include "PikzelContent/MaterialContent.h"
#include "PikzelContent/SceneContent.h"
#include "PikzelContent/Validation.h"
#include "Shared/ProjectBuild.h"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <format>
#include <iostream>
#include <iterator>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace pk = Pikzel;

namespace {

constexpr std::string_view s_Usage = R"(Usage:
   PikzelContent describe [<project>] [<name>...]
   PikzelContent assets <project> [<text>]
   PikzelContent create <file>
   PikzelContent query <file> [<target>...]
   PikzelContent set <file> <target> <value>
   PikzelContent add <file> <target> [<parent or type>]
   PikzelContent remove <file> <target>
   PikzelContent edit <file> <script or ->
   PikzelContent validate <project or file>...
Options: --build
Targets: Player, Player:Light, Player:Light.intensity, Player:MeshInstance.materials.0.material, Lamp*:Light.intensity
In a graph: Moves/Walk:speed, "Moves/Idle->Walk:duration", "Mix.pose->Output Pose.pose", inputs:Speed, graph:skeleton
In a material: base_color)";

enum class FileKind {
   Scene,
   Prefab,
   Graph,
   Material,
};


std::optional<FileKind>
FindFileKind(const std::filesystem::path& path) {
   const std::filesystem::path extension = path.extension();
   if (extension == pk::SceneFileExtension) {
      return FileKind::Scene;
   }
   if (extension == pk::PrefabFileExtension) {
      return FileKind::Prefab;
   }
   if (extension == pk::GraphFileExtension) {
      return FileKind::Graph;
   }
   if (extension == pk::MaterialFileExtension) {
      return FileKind::Material;
   }
   return std::nullopt;
}


std::string
ReadText(const std::filesystem::path& path) {
   const std::vector<std::byte> contents = pk::Filesystem::ReadBinaryFile(path);
   return {reinterpret_cast<const char*>(contents.data()), contents.size()};
}


// The project whose Assets folder path is in.
std::filesystem::path
FindProject(const std::filesystem::path& path) {
   const std::filesystem::path absolute = std::filesystem::absolute(path).lexically_normal();
   for (std::filesystem::path directory = absolute.parent_path(); directory != directory.parent_path(); directory = directory.parent_path()) {
      if (directory.filename() == "Assets") {
         return directory.parent_path();
      }
   }
   throw std::runtime_error(std::format("'{}' is not in a project's Assets folder", pk::Filesystem::ToUtf8(path)));
}


// A project, opened as far as each command needs: its assets are read, and .NET started to find its
// script classes, when they are first asked for.
class Project {
public:
   Project(const std::filesystem::path& directory, const pk::ComponentRegistry& components)
   : m_Components(components)
   , m_Database(directory, pk::MakeSceneDependencyReader(components)) {}

   Project(const Project&) = delete;
   Project& operator=(const Project&) = delete;

   // Returns whether all of it built. The reasons are logged if not.
   bool Build() {
      Refresh();
      pk::ScriptBuilder builder(m_Database.GetProjectDirectory());
      const bool isSuccess = pk::BuildProject(m_Database, builder);
      m_Assets.reset();
      return isSuccess;
   }

   const pk::AssetDatabase& GetDatabase() {
      Refresh();
      return m_Database;
   }

   pk::ContentLookup MakeLookup() {
      return {
         .getAssets = [this]() -> std::span<const pk::ContentAsset> {
            return GetAssets();
         },
         .getScriptClasses = [this] {
            return GetScriptClasses();
         },
         .findPrefab = [this](const pk::AssetId id) {
            return FindPrefab(id);
         },
      };
   }

private:
   void Refresh() {
      if (!m_IsRefreshed) {
         m_Database.Refresh();
         m_IsRefreshed = true;
      }
   }

   const std::vector<pk::ContentAsset>& GetAssets() {
      if (m_Assets) {
         return *m_Assets;
      }
      Refresh();
      m_Assets.emplace();
      for (const pk::PrimitiveShape shape : pk::AllPrimitiveShapes) {
         m_Assets->push_back({.id = pk::GetPrimitiveMeshId(shape), .type = pk::AssetType::Mesh, .name = std::string(pk::GetPrimitiveName(shape)), .isMain = true});
      }
      m_Assets->push_back({.id = pk::GetPrimitiveMaterialId(), .type = pk::AssetType::Material, .name = std::string(pk::FindPrimitiveAssetName(pk::GetPrimitiveMaterialId()).value_or("Default")), .isMain = true});
      m_Assets->push_back({.id = pk::GetDefaultFontId(), .type = pk::AssetType::Font, .name = "Default Font", .isMain = true});
      std::size_t staleCount = 0;
      for (const pk::AssetSource& source : m_Database.GetSources()) {
         staleCount += source.state == pk::AssetSourceState::Stale ? 1 : 0;
         const std::string path = pk::Filesystem::ToUtf8(source.path.generic_u8string());
         for (std::size_t i = 0; i < source.assets.size(); ++i) {
            m_Assets->push_back({.id = source.assets[i].id, .type = source.assets[i].type, .source = path, .name = source.assets[i].name, .isMain = i == 0});
         }
      }
      if (staleCount > 0) {
         PKZL_LOG_WARN("{} of the project's sources have changed since they were compiled, so their assets may not be as listed. --build compiles them", staleCount);
      }
      return *m_Assets;
   }

   const std::vector<pk::ScriptClassDescription>* GetScriptClasses() {
      if (!m_AreScriptsLoaded) {
         m_AreScriptsLoaded = true;
         LoadScripts();
      }
      return m_ScriptHost ? &m_ScriptHost->GetScriptClassDescriptions() : nullptr;
   }

   void LoadScripts() {
      const pk::ScriptBuilder builder(m_Database.GetProjectDirectory());
      if (!builder.HasScripts()) {
         return;
      }
      const std::filesystem::path assembly = builder.GetOutputAssemblyPath();
      if (!std::filesystem::exists(assembly)) {
         PKZL_LOG_WARN("The project's scripts are not built, so what scripts hold is not checked. --build builds them");
         return;
      }
      const auto builtTime = std::filesystem::last_write_time(assembly);
      for (const auto& entry : std::filesystem::recursive_directory_iterator(builder.GetScriptsDirectory())) {
         if (entry.path().extension() == ".cs" && entry.last_write_time() > builtTime) {
            PKZL_LOG_WARN("The project's scripts have changed since they were built, so their fields may not be as they are here. --build builds them");
            break;
         }
      }
      m_ScriptHost.emplace();
      if (!m_ScriptHost->LoadGameAssembly(assembly)) {
         throw std::runtime_error("The project's scripts could not be loaded");
      }
   }

   const pk::Scene* FindPrefab(const pk::AssetId id) {
      if (const auto found = m_Prefabs.find(id); found != m_Prefabs.end()) {
         return &found->second;
      }
      const std::optional<std::filesystem::path> path = GetDatabase().FindSourceFile(id);
      if (!path) {
         return nullptr;
      }
      return &m_Prefabs.emplace(id, pk::LoadScene(*path, m_Components)).first->second;
   }

   const pk::ComponentRegistry& m_Components;
   pk::AssetDatabase m_Database;
   bool m_IsRefreshed = false;
   std::optional<std::vector<pk::ContentAsset>> m_Assets;
   bool m_AreScriptsLoaded = false;
   std::optional<pk::ScriptHost> m_ScriptHost;
   std::unordered_map<pk::AssetId, pk::Scene> m_Prefabs;
};


struct Arguments {
   std::string command;
   // As UTF-8, as files and names are.
   std::vector<std::string> values;
   bool isBuilding = false;

   std::filesystem::path GetPath(const std::size_t index) const {
      return pk::Filesystem::FromUtf8(values[index]);
   }

   void RequireCount(const std::size_t min, const std::size_t max) const {
      if (values.size() < min || values.size() > max) {
         throw std::runtime_error(std::format("Wrong number of arguments for {}.\n{}", command, s_Usage));
      }
   }
};


Arguments
ParseArguments(const std::span<char*> arguments) {
   Arguments result;
   for (std::size_t i = 1; i < arguments.size(); ++i) {
      // argv is in the system's narrow encoding, which path converts from.
      std::string argument = pk::Filesystem::ToUtf8(std::filesystem::path(arguments[i]));
      // Only this, so that a value may start with dashes.
      if (argument == "--build") {
         result.isBuilding = true;
      } else if (result.command.empty()) {
         result.command = std::move(argument);
      } else {
         result.values.push_back(std::move(argument));
      }
   }
   return result;
}


class Tool {
public:
   explicit Tool(Arguments arguments)
   : m_Arguments(std::move(arguments)) {
      // The same components as the editor and PikzelRun register.
      pk::RegisterSceneComponents(m_Components);
      pk::RegisterPhysicsComponents(m_Components);
      pk::RegisterGameplayComponents(m_Components);
      pk::RegisterAiComponents(m_Components);
      pk::RegisterScriptComponents(m_Components);
      pk::RegisterAnimationNodes(m_Nodes);
   }

   // Returns whether everything asked for was done.
   bool Run() {
      const std::string& command = m_Arguments.command;
      if (command == "describe") {
         return Describe();
      }
      if (command == "assets") {
         return ListAssets();
      }
      if (command == "create") {
         return Create();
      }
      if (command == "query") {
         return Query();
      }
      if (command == "set" || command == "add" || command == "remove" || command == "edit") {
         return Edit();
      }
      if (command == "validate") {
         return Validate();
      }
      throw std::runtime_error(std::format("{}{}", command.empty() ? "" : std::format("'{}' is not a command. ", command), s_Usage));
   }

private:
   // Building is part of opening, so that nothing is read before it.
   Project& OpenProject(const std::filesystem::path& directory) {
      m_Project.emplace(directory, m_Components);
      m_IsBuilt = !m_Arguments.isBuilding || m_Project->Build();
      return *m_Project;
   }

   void RequireBuilt() const {
      if (!m_IsBuilt) {
         throw std::runtime_error("The project did not build, so nothing was done");
      }
   }

   bool Describe() {
      std::size_t firstName = 0;
      std::optional<pk::ContentLookup> lookup;
      if (!m_Arguments.values.empty() && pk::AssetDatabase::IsProjectDirectory(m_Arguments.GetPath(0))) {
         lookup = OpenProject(m_Arguments.GetPath(0)).MakeLookup();
         RequireBuilt();
         firstName = 1;
      } else if (m_Arguments.isBuilding) {
         throw std::runtime_error("--build needs a project to build");
      }
      const pk::ContentLookup* const lookupPointer = lookup ? &*lookup : nullptr;
      if (firstName == m_Arguments.values.size()) {
         std::cout << pk::ListDescribed(m_Components, m_Nodes, lookupPointer);
         return true;
      }
      for (std::size_t i = firstName; i < m_Arguments.values.size(); ++i) {
         const std::string& name = m_Arguments.values[i];
         const std::optional<std::string> description = pk::Describe(name, m_Components, m_Nodes, lookupPointer);
         if (!description) {
            throw std::runtime_error(std::format("There is no component, node type or graph kind '{}', nor is it \"material\"{}", name, lookup ? ", and no script class" : ". A script class is described with its project: describe <project> <class>"));
         }
         std::cout << *description;
      }
      return true;
   }

   bool ListAssets() {
      m_Arguments.RequireCount(1, 2);
      const pk::ContentLookup lookup = OpenProject(m_Arguments.GetPath(0)).MakeLookup();
      RequireBuilt();
      const std::string text = m_Arguments.values.size() > 1 ? m_Arguments.values[1] : std::string();
      for (const pk::ContentAsset& asset : lookup.getAssets()) {
         // The asset's name too, which the reference of a main asset leaves out.
         const std::string line = std::format("{}  {}  {}", asset.id, pk::GetAssetTypeName(asset.type), pk::GetAssetReference(asset));
         if (line.contains(text) || asset.name.contains(text)) {
            std::cout << line << "\n";
         }
      }
      return true;
   }

   static FileKind RequireFileKind(const std::filesystem::path& path) {
      const std::optional<FileKind> kind = FindFileKind(path);
      if (!kind) {
         throw std::runtime_error(std::format("'{}' is not a scene, prefab, graph or material, which end in {}, {}, {} and {}", pk::Filesystem::ToUtf8(path), pk::SceneFileExtension, pk::PrefabFileExtension, pk::GraphFileExtension, pk::MaterialFileExtension));
      }
      return *kind;
   }

   FileKind OpenFile(const std::filesystem::path& path) {
      const FileKind kind = RequireFileKind(path);
      OpenProject(FindProject(path));
      return kind;
   }

   // Makes what the editor's asset browser would, but for a scene, which it starts with a sun and a
   // sky: here it is empty, for whoever asked to say what is in it.
   bool Create() {
      m_Arguments.RequireCount(1, 1);
      const std::filesystem::path path = std::filesystem::absolute(m_Arguments.GetPath(0)).lexically_normal();
      const FileKind kind = RequireFileKind(path);
      const std::filesystem::path project = FindProject(path);
      if (!pk::AssetDatabase::IsProjectDirectory(project)) {
         throw std::runtime_error(std::format("'{}' is not a project", pk::Filesystem::ToUtf8(project)));
      }
      if (std::filesystem::exists(path)) {
         throw std::runtime_error(std::format("'{}' already exists", pk::Filesystem::ToUtf8(path)));
      }
      std::filesystem::create_directories(path.parent_path());
      if (kind == FileKind::Graph) {
         // The only kind of graph that is a file of its own so far.
         pk::SaveGraph(pk::Graph(std::string(pk::AnimationGraphKind)), m_Nodes, path);
      } else if (kind == FileKind::Material) {
         pk::SaveMaterialSource(path, pk::CreateNewMaterial());
      } else {
         pk::Scene scene;
         if (kind == FileKind::Prefab) {
            // A prefab has exactly one root.
            scene.CreateEntity(pk::Filesystem::ToUtf8(path.stem()));
         }
         pk::SaveScene(scene, m_Components, path);
      }
      // Opened now that there is a file for it to find, and to compile if it is building.
      const pk::AssetId id = OpenProject(project).GetDatabase().ReadOrCreateSourceId(path);
      pk::Json line = {{"created", pk::Filesystem::ToUtf8(path.lexically_relative(project / "Assets").generic_u8string())}, {"id", std::format("{}", id)}};
      if (kind == FileKind::Scene) {
         // A project's first scene is the one it starts with, as in the editor. Later ones are not.
         pk::ProjectSettings settings = pk::LoadProjectSettings(project);
         if (settings.startupScene.IsNull() && settings.formerStartupScene.empty()) {
            settings.startupScene = id;
            pk::SaveProjectSettings(project, settings);
            line["isStartupScene"] = true;
         }
      }
      std::cout << line.dump() << "\n";
      return m_IsBuilt;
   }

   pk::Graph LoadGraphWithoutLoss(const std::filesystem::path& path) const {
      std::vector<pk::Diagnostic> diagnostics;
      pk::Graph graph = pk::LoadGraph(path, m_Nodes, diagnostics);
      if (!diagnostics.empty()) {
         throw std::runtime_error(std::format("'{}' holds things that saving it would lose, so it was not changed. {}", pk::Filesystem::ToUtf8(path), pk::FormatDiagnostic(diagnostics.front(), graph, m_Nodes)));
      }
      return graph;
   }

   bool Query() {
      m_Arguments.RequireCount(1, static_cast<std::size_t>(-1));
      const std::filesystem::path path = m_Arguments.GetPath(0);
      const FileKind kind = OpenFile(path);
      RequireBuilt();
      const std::span<const std::string> targets = std::span(m_Arguments.values).subspan(1);
      // Everything first, so that a mistake in one target is not lost below the output of the rest.
      std::string output;
      if (kind == FileKind::Graph) {
         std::vector<pk::Diagnostic> diagnostics;
         const pk::Graph graph = pk::LoadGraph(path, m_Nodes, diagnostics);
         for (const pk::Diagnostic& diagnostic : diagnostics) {
            PKZL_LOG_WARN("{}", pk::FormatDiagnostic(diagnostic, graph, m_Nodes));
         }
         for (const std::string& target : targets) {
            output += pk::QueryGraph(graph, m_Nodes, pk::ParseTarget(target), path.parent_path());
         }
         if (targets.empty()) {
            output = pk::OutlineGraph(graph, m_Nodes, path.parent_path());
         }
      } else if (kind == FileKind::Material) {
         const pk::MaterialAsset material = pk::LoadMaterialSource(path);
         for (const std::string& unknown : pk::FindUnknownMaterialFields(pk::Json::parse(ReadText(path)))) {
            PKZL_LOG_WARN("A material has no field '{}', so it is ignored", unknown);
         }
         for (const std::string& target : targets) {
            output += pk::QueryMaterial(material, pk::ParseTarget(target));
         }
         if (targets.empty()) {
            output = pk::OutlineMaterial(material);
         }
      } else {
         const pk::Scene scene = pk::LoadScene(path, m_Components);
         for (const std::string& target : targets) {
            output += pk::QueryScene(scene, m_Components, pk::ParseTarget(target), path.parent_path());
         }
         if (targets.empty()) {
            output = pk::OutlineScene(scene, m_Components);
         }
      }
      std::cout << output;
      return true;
   }

   std::vector<pk::ScriptedEdit> ReadEdits() const {
      const std::vector<std::string>& values = m_Arguments.values;
      if (m_Arguments.command == "edit") {
         m_Arguments.RequireCount(2, 2);
         return pk::ParseEditScript(values[1] == "-" ? std::string(std::istreambuf_iterator<char>(std::cin), {}) : ReadText(m_Arguments.GetPath(1)));
      }
      pk::ContentEdit edit;
      if (m_Arguments.command == "set") {
         m_Arguments.RequireCount(3, 3);
         edit.kind = pk::ContentEdit::Kind::Set;
      } else if (m_Arguments.command == "add") {
         m_Arguments.RequireCount(2, 3);
         edit.kind = pk::ContentEdit::Kind::Add;
      } else {
         m_Arguments.RequireCount(2, 2);
         edit.kind = pk::ContentEdit::Kind::Remove;
      }
      edit.target = pk::ParseTarget(values[1]);
      if (values.size() > 2) {
         edit.value = values[2];
      }
      return {{.edit = std::move(edit)}};
   }

   // A graph may be left unfinished, with an input still to be linked, as it may be in the graph editor,
   // so what is wrong with it does not stop it being saved. But it is worth saying at once.
   void WarnOfNewProblems(const std::string& before, const std::string& after, const pk::ContentLookup& lookup, const std::filesystem::path& baseDirectory) const {
      const std::vector<pk::ContentProblem> oldProblems = pk::ValidateGraphText(before, m_Nodes, lookup, baseDirectory);
      for (const pk::ContentProblem& problem : pk::ValidateGraphText(after, m_Nodes, lookup, baseDirectory)) {
         const bool isOld = std::ranges::any_of(oldProblems, [&](const pk::ContentProblem& old) {
            return old.where == problem.where && old.message == problem.message;
         });
         if (!isOld) {
            PKZL_LOG_WARN("After the changes: {}{}{}", problem.where, problem.where.empty() ? "" : ": ", problem.message);
         }
      }
   }

   bool Edit() {
      const std::vector<pk::ScriptedEdit> edits = ReadEdits();
      const std::filesystem::path path = m_Arguments.GetPath(0);
      const FileKind kind = OpenFile(path);
      RequireBuilt();
      const pk::ContentLookup lookup = m_Project->MakeLookup();
      std::string output;
      const auto apply = [&](const auto& makeEdit) {
         for (const pk::ScriptedEdit& scripted : edits) {
            try {
               output += makeEdit(scripted.edit);
            } catch (const std::exception& e) {
               throw std::runtime_error(std::format("{}{}. Nothing was changed", scripted.line > 0 ? std::format("line {}: ", scripted.line) : "", e.what()));
            }
         }
      };

      if (kind == FileKind::Graph) {
         pk::Graph graph = LoadGraphWithoutLoss(path);
         const pk::ValueContext context{.lookup = lookup, .resolveEntity = {}, .assetType = {}, .baseDirectory = path.parent_path()};
         pk::GraphContentEditor editor(graph, m_Nodes, context);
         apply([&](const pk::ContentEdit& edit) {
            return editor.Apply(edit);
         });
         editor.Finish();
         WarnOfNewProblems(ReadText(path), pk::SerializeGraph(graph, m_Nodes, path.parent_path()), lookup, path.parent_path());
         pk::SaveGraph(graph, m_Nodes, path);
      } else if (kind == FileKind::Material) {
         pk::MaterialAsset material = pk::LoadMaterialSource(path);
         if (const std::vector<std::string> unknown = pk::FindUnknownMaterialFields(pk::Json::parse(ReadText(path))); !unknown.empty()) {
            throw std::runtime_error(std::format("'{}' holds things that saving it would lose, so it was not changed. The first: a material has no field '{}'", pk::Filesystem::ToUtf8(path), unknown.front()));
         }
         apply([&](const pk::ContentEdit& edit) {
            return pk::ApplyMaterialEdit(material, edit, lookup);
         });
         pk::SaveMaterialSource(path, material);
      } else {
         // Loading skips what it does not know, and saving would then lose it.
         if (const std::vector<pk::ContentProblem> losses = pk::FindSceneLosses(ReadText(path), m_Components, path.parent_path()); !losses.empty()) {
            throw std::runtime_error(std::format("'{}' holds things that saving it would lose, so it was not changed. The validate command lists them all. The first: {}{}{}", pk::Filesystem::ToUtf8(path), losses.front().where, losses.front().where.empty() ? "" : ": ", losses.front().message));
         }
         pk::Scene scene = pk::LoadScene(path, m_Components);
         pk::SceneEditor editor(scene, m_Components, lookup, path.parent_path());
         apply([&](const pk::ContentEdit& edit) {
            return editor.Apply(edit);
         });
         try {
            editor.Finish();
            if (kind == FileKind::Prefab) {
               pk::GetPrefabRoot(scene);
            }
         } catch (const std::exception& e) {
            throw std::runtime_error(std::format("After the changes, {}. Nothing was changed", e.what()));
         }
         pk::SaveScene(scene, m_Components, path);
      }
      std::cout << output;
      return true;
   }

   // Prints the problems in one file, and returns whether none is an error.
   static bool Report(const std::string& file, const std::span<const pk::ContentProblem> problems) {
      for (const pk::ContentProblem& problem : problems) {
         std::cout << std::format("{}: {}: {}{}{}\n", file, problem.isError ? "error" : "warning", problem.where, problem.where.empty() ? "" : ": ", problem.message);
      }
      return std::ranges::none_of(problems, &pk::ContentProblem::isError);
   }

   bool ValidateFile(const std::filesystem::path& path, const FileKind kind, const std::string& name, const pk::ContentLookup& lookup) const {
      const std::string text = ReadText(path);
      if (kind == FileKind::Material) {
         return Report(name, pk::ValidateMaterialText(text, lookup));
      }
      return Report(name, kind == FileKind::Graph ? pk::ValidateGraphText(text, m_Nodes, lookup, path.parent_path()) : pk::ValidateScene(text, kind == FileKind::Prefab, m_Components, lookup, path.parent_path()));
   }

   // Every scene, prefab, graph and material in the project, the sources that do not compile, and its settings.
   bool ValidateProject(const pk::ContentLookup& lookup, std::size_t& fileCount) {
      bool isValid = true;
      const pk::AssetDatabase& database = m_Project->GetDatabase();
      for (const pk::AssetSource& source : database.GetSources()) {
         const std::string name = pk::Filesystem::ToUtf8(source.path.generic_u8string());
         ++fileCount;
         if (const std::optional<FileKind> kind = FindFileKind(source.path)) {
            isValid = ValidateFile(database.GetAssetsDirectory() / source.path, *kind, name, lookup) && isValid;
         } else if (source.state == pk::AssetSourceState::Failed) {
            const pk::ContentProblem problem{.message = source.error};
            isValid = Report(name, std::span(&problem, 1)) && isValid;
         }
      }
      for (const pk::SourceWithoutId& source : database.GetSourcesWithoutId()) {
         const pk::ContentProblem problem{.message = std::format("its .meta file could not be written: {}", source.error)};
         isValid = Report(pk::Filesystem::ToUtf8(source.path.generic_u8string()), std::span(&problem, 1)) && isValid;
      }
      std::optional<pk::ContentProblem> settingsProblem;
      try {
         const pk::ProjectSettings settings = pk::LoadProjectSettings(database.GetProjectDirectory());
         // Among the sources rather than the assets, as a scene just made is not compiled yet.
         const pk::AssetSource* const startup = database.FindSource(settings.startupScene);
         if (!settings.startupScene.IsNull() && (startup == nullptr || FindFileKind(startup->path) != FileKind::Scene)) {
            settingsProblem = {.message = std::format("startupScene is {}, which is not a scene of the project", settings.startupScene)};
         }
      } catch (const std::exception& e) {
         settingsProblem = {.message = e.what()};
      }
      if (settingsProblem) {
         isValid = Report("Project.json", std::span(&*settingsProblem, 1)) && isValid;
      }
      return isValid;
   }

   bool Validate() {
      m_Arguments.RequireCount(1, static_cast<std::size_t>(-1));
      const auto findProject = [&](const std::size_t index) {
         const std::filesystem::path path = m_Arguments.GetPath(index);
         return std::filesystem::weakly_canonical(pk::AssetDatabase::IsProjectDirectory(path) ? path : FindProject(path));
      };
      const std::filesystem::path project = findProject(0);
      for (std::size_t i = 1; i < m_Arguments.values.size(); ++i) {
         if (findProject(i) != project) {
            throw std::runtime_error("The files are in different projects: validate one project at a time");
         }
      }
      const pk::ContentLookup lookup = OpenProject(project).MakeLookup();
      // What did not build is a problem like any other, so the rest is still looked for.
      bool isValid = m_IsBuilt;
      std::size_t fileCount = 0;
      for (std::size_t i = 0; i < m_Arguments.values.size(); ++i) {
         const std::filesystem::path path = m_Arguments.GetPath(i);
         if (pk::AssetDatabase::IsProjectDirectory(path)) {
            isValid = ValidateProject(lookup, fileCount) && isValid;
            continue;
         }
         const std::optional<FileKind> kind = FindFileKind(path);
         if (!kind) {
            throw std::runtime_error(std::format("'{}' is not a scene, prefab, graph or material", m_Arguments.values[i]));
         }
         isValid = ValidateFile(path, *kind, m_Arguments.values[i], lookup) && isValid;
         ++fileCount;
      }
      std::cout << std::format("{} file{} checked: {}\n", fileCount, fileCount == 1 ? "" : "s", isValid ? "no errors" : "errors found");
      return isValid;
   }

private:
   Arguments m_Arguments;
   pk::ComponentRegistry m_Components;
   pk::NodeRegistry m_Nodes;
   std::optional<Project> m_Project;
   bool m_IsBuilt = true;
};

}


int
main(const int argc, char* argv[]) {
   pk::Log::Init({.isOnStandardError = true});
   int exitCode = 1;
   try {
      Arguments arguments = ParseArguments(std::span(argv, static_cast<std::size_t>(argc)));
      // Progress is worth seeing for a build, and is noise around anything else.
      const auto level = arguments.isBuilding ? spdlog::level::info : spdlog::level::warn;
      pk::Log::GetCoreLogger().set_level(level);
      pk::Log::GetAppLogger().set_level(level);
      Tool tool(std::move(arguments));
      exitCode = tool.Run() ? 0 : 1;
   } catch (const std::exception& e) {
      PKZL_LOG_FATAL("{}", e.what());
   }
   std::cout.flush();
   pk::Log::Shutdown();
   return exitCode;
}
