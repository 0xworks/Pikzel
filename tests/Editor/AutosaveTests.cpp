#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Guid.h"
#include "PikzelEd/Autosave.h"
#include "PikzelEd/DocumentFile.h"
#include "PikzelEd/EntityEdits.h"
#include "EditorTestUtils.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace pk = Pikzel;

namespace {

constexpr std::string_view s_Extension = ".pkscene";

const pk::AssetId s_First = pk::DeriveGuid({}, "First");
const pk::AssetId s_Second = pk::DeriveGuid({}, "Second");
const pk::AssetId s_Third = pk::DeriveGuid({}, "Third");
const pk::AssetId s_Untitled;


// A project folder, with a scene file of its own for the recovery files to be compared with.
struct Project {
   TemporaryDirectory directory{"Autosave"};
   pk::Autosave autosave{directory.GetPath()};
   std::filesystem::path autosaveDirectory = directory.GetPath() / "Library" / "Autosave";
   std::filesystem::path file = directory.GetPath() / "Level.pkscene";

   Project() {
      WriteText(file, "saved");
   }

   static void WriteText(const std::filesystem::path& path, const std::string_view text) {
      pk::Filesystem::WriteFile(path, std::as_bytes(std::span(text)));
   }

   static std::string ReadText(const std::filesystem::path& path) {
      const std::vector<std::byte> contents = pk::Filesystem::ReadBinaryFile(path);
      return std::string(reinterpret_cast<const char*>(contents.data()), contents.size());
   }

   // Sets when a file was written, relative to now, rather than waiting between writes for the
   // clock to move.
   static void SetAge(const std::filesystem::path& path, const std::chrono::seconds age) {
      std::filesystem::last_write_time(path, std::filesystem::file_time_type::clock::now() - age);
   }

   std::filesystem::path GetPath(const pk::AssetId id) const {
      return autosave.GetPath(id, s_Extension);
   }
};

}


TEST_CASE("Recovery files are kept in the project's Library, named by source id", "[Editor][Autosave]") {
   const Project project;
   CHECK(project.GetPath(s_First) == project.autosaveDirectory / (std::format("{}", s_First) + ".pkscene"));
   CHECK(project.GetPath(s_Untitled) == project.autosaveDirectory / "Untitled.pkscene");
   CHECK(project.autosave.GetPath(s_First, ".pkgraph") != project.GetPath(s_First));
}


TEST_CASE("A recovery file is written, read back and removed", "[Editor][Autosave]") {
   const Project project;
   Project::SetAge(project.file, std::chrono::seconds(60));
   CHECK_FALSE(project.autosave.Read(s_First, s_Extension, project.file));

   // Exactly as given, whatever it holds.
   const std::string text("line\r\nline\n\0end", 15);
   project.autosave.Write(s_First, s_Extension, text);
   CHECK(project.autosave.Read(s_First, s_Extension, project.file) == text);
   CHECK(Project::ReadText(project.file) == "saved");

   project.autosave.Write(s_First, s_Extension, "again");
   CHECK(project.autosave.Read(s_First, s_Extension, project.file) == "again");

   project.autosave.Remove(s_First, s_Extension);
   CHECK_FALSE(std::filesystem::exists(project.GetPath(s_First)));
   CHECK_FALSE(project.autosave.Read(s_First, s_Extension, project.file));
   // Removing one that is not there is no error.
   CHECK_NOTHROW(project.autosave.Remove(s_First, s_Extension));
}


TEST_CASE("A recovery file older than the document's file is removed, not recovered", "[Editor][Autosave]") {
   const Project project;
   project.autosave.Write(s_First, s_Extension, "old");
   Project::SetAge(project.GetPath(s_First), std::chrono::seconds(60));

   CHECK_FALSE(project.autosave.Read(s_First, s_Extension, project.file));
   CHECK_FALSE(std::filesystem::exists(project.GetPath(s_First)));
   CHECK(Project::ReadText(project.file) == "saved");
}


TEST_CASE("A recovery file is kept when the document's own file is missing", "[Editor][Autosave]") {
   const Project project;
   std::filesystem::remove(project.file);
   project.autosave.Write(s_First, s_Extension, "only copy");
   CHECK(project.autosave.Read(s_First, s_Extension, project.file) == "only copy");
   CHECK(std::filesystem::exists(project.GetPath(s_First)));
}


TEST_CASE("An untitled scene's recovery file has no file to be older than", "[Editor][Autosave]") {
   const Project project;
   project.autosave.Write(s_Untitled, s_Extension, "untitled");
   Project::SetAge(project.GetPath(s_Untitled), std::chrono::seconds(60));
   CHECK(project.autosave.Read(s_Untitled, s_Extension, {}) == "untitled");
   CHECK(project.autosave.Read(s_Untitled, s_Extension, project.file) == "untitled");
}


TEST_CASE("Recovery files are found newest first", "[Editor][Autosave]") {
   const Project project;
   // No Autosave folder yet.
   CHECK(project.autosave.Find(s_Extension).empty());

   for (const pk::AssetId id : {s_First, s_Second, s_Third, s_Untitled}) {
      project.autosave.Write(id, s_Extension, "text");
   }
   Project::SetAge(project.GetPath(s_First), std::chrono::seconds(30));
   Project::SetAge(project.GetPath(s_Second), std::chrono::seconds(10));
   Project::SetAge(project.GetPath(s_Third), std::chrono::seconds(40));
   Project::SetAge(project.GetPath(s_Untitled), std::chrono::seconds(20));

   // Other kinds of document, and files auto-save did not write or did not finish.
   project.autosave.Write(s_First, ".pkgraph", "graph");
   Project::WriteText(project.autosaveDirectory / "Notes.pkscene", "not named by an id");
   Project::WriteText(project.autosaveDirectory / (std::format("{}", s_First) + ".pkscene.tmp"), "partial");

   CHECK(project.autosave.Find(s_Extension) == std::vector{s_Second, s_Untitled, s_First, s_Third});
   CHECK(project.autosave.Find(".pkgraph") == std::vector{s_First});
   CHECK(project.autosave.Find(".pkprefab").empty());
}


TEST_CASE("A recovery file that cannot be read is reported and left alone", "[Editor][Autosave]") {
   const Project project;
   // A folder in its place: there, but not readable as a file, on every platform.
   std::filesystem::create_directories(project.GetPath(s_Untitled));
   CHECK_THROWS_AS(project.autosave.Read(s_Untitled, s_Extension, {}), std::runtime_error);
   CHECK(std::filesystem::exists(project.GetPath(s_Untitled)));
}


TEST_CASE("A failed write leaves the previous recovery file intact", "[Editor][Autosave]") {
   const Project project;
   Project::SetAge(project.file, std::chrono::seconds(60));
   pk::AutosaveCopy copy(project.autosave, s_Extension);
   copy.Write(s_First, "good");

   // A folder where the temporary file goes stops the write.
   std::filesystem::path blocker = project.GetPath(s_First);
   blocker += ".tmp";
   std::filesystem::create_directories(blocker);
   CHECK_THROWS_AS(copy.Write(s_First, "newer"), std::runtime_error);
   CHECK(project.autosave.Read(s_First, s_Extension, project.file) == "good");

   // The text was not written, so the next auto-save tries it again.
   std::filesystem::remove(blocker);
   copy.Write(s_First, "newer");
   CHECK(project.autosave.Read(s_First, s_Extension, project.file) == "newer");
}


TEST_CASE("Writing reports a folder that cannot be created", "[Editor][Autosave]") {
   const Project project;
   Project::WriteText(project.directory.GetPath() / "Library", "a file where the folder goes");
   CHECK_THROWS_AS(project.autosave.Write(s_First, s_Extension, "text"), std::runtime_error);
   CHECK(project.autosave.Find(s_Extension).empty());
}


TEST_CASE("A document's copy is written only when it has changed", "[Editor][Autosave]") {
   const Project project;
   const std::filesystem::path path = project.GetPath(s_First);
   pk::AutosaveCopy copy(project.autosave, s_Extension);
   copy.Write(s_First, "one");

   // Changed behind the copy's back, so that a write shows.
   Project::WriteText(path, "marker");
   copy.Write(s_First, "one");
   CHECK(Project::ReadText(path) == "marker");
   copy.Write(s_First, "two");
   CHECK(Project::ReadText(path) == "two");

   // Once removed, the same text is written again.
   copy.Remove();
   CHECK_FALSE(std::filesystem::exists(path));
   copy.Write(s_First, "two");
   CHECK(Project::ReadText(path) == "two");
}


TEST_CASE("A recovered copy is written again only once the document changes", "[Editor][Autosave]") {
   const Project project;
   Project::SetAge(project.file, std::chrono::seconds(60));
   const std::filesystem::path path = project.GetPath(s_First);
   project.autosave.Write(s_First, s_Extension, "recovered");

   pk::AutosaveCopy copy(project.autosave, s_Extension);

   SECTION("Recovered, it is this document's") {
      std::string document;
      CHECK(copy.Recover(s_First, project.file, [&](const std::string& text) {
         document = text;
      }));
      CHECK(document == "recovered");
      Project::WriteText(path, "marker");
      copy.Write(s_First, "recovered");
      CHECK(Project::ReadText(path) == "marker");
      copy.Write(s_First, "changed");
      CHECK(Project::ReadText(path) == "changed");
      copy.Remove();
      CHECK_FALSE(std::filesystem::exists(path));
   }

   SECTION("One that fails to recover is left, and never written over") {
      CHECK_THROWS_AS(copy.Recover(s_First, project.file, [](const std::string&) {
         throw std::runtime_error("not a scene");
      }), std::runtime_error);
      copy.Remove();
      CHECK(Project::ReadText(path) == "recovered");

      copy.Write(s_First, "new work");
      CHECK(Project::ReadText(path) == "new work");
      const std::string kept = std::format("{} (kept 1).pkscene", s_First);
      CHECK(Project::ReadText(project.autosaveDirectory / kept) == "recovered");
      // Only the new one is offered next time.
      CHECK(project.autosave.Find(s_Extension) == std::vector{s_First});
      copy.Remove();
      CHECK(Project::ReadText(project.autosaveDirectory / kept) == "recovered");
   }

   SECTION("With none to recover, nothing is done") {
      CHECK_FALSE(copy.Recover(s_Second, project.file, [](const std::string&) {
         FAIL("There is nothing to recover");
      }));
   }
}


TEST_CASE("A new untitled scene does not write over an earlier one's recovery file", "[Editor][Autosave]") {
   const Project project;
   for (const std::string_view text : {"first", "second", "third"}) {
      // Each in a session that ended without closing normally, and was followed by one that opened
      // something else.
      pk::AutosaveCopy copy(project.autosave, s_Extension);
      copy.Write(s_Untitled, std::string(text));
   }
   CHECK(Project::ReadText(project.GetPath(s_Untitled)) == "third");
   CHECK(Project::ReadText(project.autosaveDirectory / "Untitled (kept 1).pkscene") == "first");
   CHECK(Project::ReadText(project.autosaveDirectory / "Untitled (kept 2).pkscene") == "second");
}


TEST_CASE("Auto-save is due every interval, once no edit is under way", "[Editor][Autosave]") {
   const pk::AutosaveTimer::TimePoint start;
   constexpr std::chrono::seconds interval = pk::AutosaveTimer::Interval;
   constexpr std::chrono::seconds second(1);
   pk::AutosaveTimer timer(start);
   CHECK_FALSE(timer.IsDue(start, false));
   CHECK_FALSE(timer.IsDue(start + interval - second, false));
   CHECK(timer.IsDue(start + interval, false));
   CHECK_FALSE(timer.IsDue(start + interval, false));
   CHECK_FALSE(timer.IsDue(start + 2 * interval - second, false));

   // Held off by a drag, it comes as soon as that ends, and the next an interval after it.
   CHECK_FALSE(timer.IsDue(start + 2 * interval, true));
   CHECK_FALSE(timer.IsDue(start + 2 * interval + 30 * second, true));
   CHECK(timer.IsDue(start + 2 * interval + 31 * second, false));
   CHECK_FALSE(timer.IsDue(start + 3 * interval + 30 * second, false));
   CHECK(timer.IsDue(start + 3 * interval + 31 * second, false));

   // However long it was held off, there is only one to catch up on.
   CHECK(timer.IsDue(start + 10 * interval, false));
   CHECK_FALSE(timer.IsDue(start + 10 * interval + second, false));
}


namespace {

// A scene open in the editor, as Editor and PrefabEditorPanel keep theirs: its contents and history,
// its file, and its recovery file. Crash leaves the recovery file as it is, for the next Session.
struct Session {
   // Outlives the sessions of one test.
   struct Disk {
      EditorFixture project;
      std::filesystem::path file = project.database.GetAssetsDirectory() / "Level.pkscene";
      pk::Autosave autosave{project.directory.GetPath()};
      pk::AssetId id;

      Disk() {
         pk::Scene contents;
         contents.CreateEntity("Saved");
         WriteOutside(contents);
         project.database.Refresh();
         id = project.database.ReadOrCreateSourceId(file);
         Project::SetAge(file, std::chrono::seconds(60));
      }

      void WriteOutside(const pk::Scene& contents) const {
         Project::WriteText(file, pk::SerializeScene(contents, project.components, file.parent_path()));
      }

      bool HasCopy() const {
         return std::filesystem::exists(autosave.GetPath(id, pk::SceneFileExtension));
      }
   };

   Disk& disk;
   pk::Scene scene{1};
   pk::UndoHistory history;
   pk::EditorContext context{
      .scene = scene,
      .components = disk.project.components,
      .history = history,
      .assetDatabase = disk.project.database,
      .assetManager = disk.project.assets,
      .prefabs = disk.project.prefabs,
      .clipboard = disk.project.clipboard,
      .collisionLayers = disk.project.collisionLayers,
      .scriptClasses = disk.project.scriptClasses,
      .scriptClassDescriptions = disk.project.scriptClassDescriptions,
   };
   pk::DocumentFile file;
   pk::AutosaveCopy autosave{disk.autosave, pk::SceneFileExtension};
   bool isRecovered = false;

   explicit Session(Disk& openedDisk)
   : disk(openedDisk) {
      file.Load(disk.file, [&](const std::string& text) {
         pk::ReplaceSceneContents(context, Parse(text), "Open");
      });
      history.Clear();
      isRecovered = autosave.Recover(disk.id, disk.file, [&](const std::string& text) {
         pk::ReplaceSceneContents(context, Parse(text), "Recover Unsaved Changes");
      });
   }

   pk::Scene Parse(const std::string& text) const {
      return pk::DeserializeScene(text, context.components, disk.file.parent_path());
   }

   std::string GetText() const {
      return pk::SerializeScene(scene, context.components, disk.file.parent_path());
   }

   void Undo() {
      context.selection.Set(history.Undo(scene, context.components));
   }

   void Redo() {
      context.selection.Set(history.Redo(scene, context.components));
   }

   bool IsModified() const {
      return !history.IsSaved() || file.GetChange() == pk::FileChange::Missing;
   }

   void Autosave() {
      autosave.Update(disk.id, disk.file, IsModified(), [this] {
         return GetText();
      });
   }

   void Save() {
      file.Write(disk.file, GetText());
      history.MarkSaved();
      autosave.Remove();
   }

   pk::FileChange CheckFile() {
      return file.Check(disk.file, IsModified(), [this](const std::string& text) {
         Parse(text);
      });
   }
};

}


TEST_CASE("A document is auto-saved only while it has unsaved changes", "[Editor][Autosave]") {
   Session::Disk disk;
   const std::string saved = Project::ReadText(disk.file);
   Session session(disk);
   CHECK_FALSE(session.isRecovered);
   session.Autosave();
   CHECK_FALSE(disk.HasCopy());

   pk::CreateEntity(session.context, {});
   session.Autosave();
   CHECK(disk.HasCopy());
   // Never the document's own file.
   CHECK(Project::ReadText(disk.file) == saved);

   SECTION("Undone back to what was saved, there is nothing to recover") {
      session.Undo();
      session.Autosave();
      CHECK_FALSE(disk.HasCopy());
      session.Redo();
      session.Autosave();
      CHECK(disk.HasCopy());
   }

   SECTION("Saving removes the copy") {
      session.Save();
      CHECK_FALSE(disk.HasCopy());
      session.Autosave();
      CHECK_FALSE(disk.HasCopy());
      CHECK_FALSE(Session(disk).isRecovered);
   }

   SECTION("Discarding the changes, or closing normally, removes the copy") {
      session.autosave.Remove();
      CHECK_FALSE(disk.HasCopy());
      CHECK_FALSE(Session(disk).isRecovered);
   }

   SECTION("A document whose file was deleted is unsaved, even with no edits") {
      session.Save();
      std::filesystem::remove(disk.file);
      CHECK(session.CheckFile() == pk::FileChange::Missing);
      session.Autosave();
      CHECK(disk.HasCopy());
   }

   SECTION("A document that cannot be written keeps the copy it has") {
      pk::CreateEntity(session.context, {});
      CHECK_THROWS_AS(session.autosave.Update(disk.id, disk.file, true, []() -> std::string {
         throw std::runtime_error("cannot be saved");
      }), std::runtime_error);
      CHECK(disk.HasCopy());
   }
}


TEST_CASE("Recovered changes are an unsaved step on top of the file", "[Editor][Autosave]") {
   Session::Disk disk;
   const std::string saved = Project::ReadText(disk.file);
   std::string edited;
   {
      Session crashed(disk);
      pk::CreateEntity(crashed.context, {});
      crashed.Autosave();
      edited = crashed.GetText();
   }

   Session session(disk);
   REQUIRE(session.isRecovered);
   CHECK(session.GetText() == edited);
   CHECK(session.IsModified());
   CHECK(session.history.GetUndoDescription() == "Recover Unsaved Changes");
   CHECK(Project::ReadText(disk.file) == saved);
   // Kept until the changes are saved or discarded, in case the editor stops again.
   CHECK(disk.HasCopy());

   SECTION("Stopping again before the next auto-save loses nothing") {
      Session again(disk);
      CHECK(again.isRecovered);
      CHECK(again.GetText() == edited);
   }

   SECTION("Undoing goes back to the file, and redoing brings the changes back") {
      session.Undo();
      CHECK(session.GetText() == saved);
      CHECK_FALSE(session.IsModified());
      session.Autosave();
      CHECK_FALSE(disk.HasCopy());

      session.Redo();
      CHECK(session.GetText() == edited);
      CHECK(session.IsModified());
      session.Autosave();
      CHECK(disk.HasCopy());
   }

   SECTION("Saving writes the changes to the file, and removes the copy") {
      session.Save();
      CHECK_FALSE(session.IsModified());
      CHECK_FALSE(disk.HasCopy());
      Session next(disk);
      CHECK_FALSE(next.isRecovered);
      CHECK(next.GetText() == edited);
   }

   SECTION("Discarding them leaves the file as it was") {
      session.autosave.Remove();
      Session next(disk);
      CHECK_FALSE(next.isRecovered);
      CHECK(next.GetText() == saved);
   }
}


TEST_CASE("Changes are recovered after the document's file was changed outside the editor", "[Editor][Autosave]") {
   Session::Disk disk;
   Session session(disk);
   pk::CreateEntity(session.context, {});
   session.Autosave();
   const std::string edited = session.GetText();
   const std::filesystem::path copy = disk.autosave.GetPath(disk.id, pk::SceneFileExtension);
   const auto changeOutside = [&](const std::string& name) {
      // The copy is older than the file, as it would be if it had been written some time before.
      Project::SetAge(copy, std::chrono::seconds(30));
      pk::Scene scene;
      scene.CreateEntity(name);
      disk.WriteOutside(scene);
      Project::SetAge(disk.file, std::chrono::seconds(20));
   };

   SECTION("While the document was open, its edits are kept, on top of the new file") {
      // More than once: each change makes the copy older than the file again.
      for (const std::string name : {"Outside", "Outside Again"}) {
         changeOutside(name);
         CHECK(session.CheckFile() == pk::FileChange::Conflict);
         session.Autosave();
         Session next(disk);
         CHECK(next.isRecovered);
         CHECK(next.GetText() == edited);
         next.Undo();
         CHECK(next.GetText() == Project::ReadText(disk.file));
      }
   }

   SECTION("Even if the change was never noticed, once auto-save is next due") {
      changeOutside("Outside");
      session.Autosave();
      CHECK(Session(disk).isRecovered);
   }

   SECTION("After the editor had stopped, the copy is out of date, and the new file is opened") {
      changeOutside("Outside");
      Session next(disk);
      CHECK_FALSE(next.isRecovered);
      CHECK_FALSE(next.IsModified());
      CHECK(next.GetText() == Project::ReadText(disk.file));
      CHECK_FALSE(disk.HasCopy());
   }
}


TEST_CASE("The documents with recovery files are found when the project opens", "[Editor][Autosave]") {
   const EditorFixture project;
   const pk::Autosave autosave(project.directory.GetPath());
   // Makes a source, and a recovery file for it written so long ago.
   const auto addSource = [&](const std::string_view name) {
      const std::filesystem::path path = project.database.GetAssetsDirectory() / name;
      Project::WriteText(path, "{}");
      return project.database.ReadOrCreateSourceId(path);
   };
   const auto addCopy = [&](const pk::AssetId id, const std::string_view extension, const int age) {
      autosave.Write(id, extension, "text");
      Project::SetAge(autosave.GetPath(id, extension), std::chrono::seconds(age));
   };
   const pk::AssetId level = addSource("Level.pkscene");
   const pk::AssetId menu = addSource("Menu.pkscene");
   const pk::AssetId crate = addSource("Crate.pkprefab");
   const pk::AssetId barrel = addSource("Barrel.pkprefab");
   const pk::AssetId walk = addSource("Walk.pkgraph");
   const pk::AssetId run = addSource("Run.pkgraph");
   pk::AssetDatabase database(project.directory.GetPath());
   database.Refresh();

   SECTION("With none, there is nothing to open") {
      const pk::DocumentsToRecover found = pk::FindDocumentsToRecover(autosave, database);
      CHECK_FALSE(found.scene);
      CHECK_FALSE(found.prefab);
      CHECK(found.graphs.empty());
   }

   SECTION("The newest scene and prefab, and every graph") {
      addCopy(level, ".pkscene", 20);
      addCopy(menu, ".pkscene", 10);
      addCopy(crate, ".pkprefab", 10);
      addCopy(barrel, ".pkprefab", 20);
      addCopy(walk, ".pkgraph", 20);
      addCopy(run, ".pkgraph", 10);
      const pk::DocumentsToRecover found = pk::FindDocumentsToRecover(autosave, database);
      CHECK(found.scene == menu);
      CHECK(found.prefab == crate);
      CHECK(found.graphs == std::vector{run, walk});
   }

   SECTION("The untitled scene, if it is the newest") {
      addCopy(level, ".pkscene", 20);
      addCopy(s_Untitled, ".pkscene", 10);
      const pk::DocumentsToRecover found = pk::FindDocumentsToRecover(autosave, database);
      REQUIRE(found.scene);
      CHECK(found.scene->IsNull());
   }

   SECTION("One whose source was deleted does not hide the others") {
      addCopy(s_First, ".pkscene", 1);
      addCopy(s_Untitled, ".pkscene", 10);
      addCopy(s_First, ".pkprefab", 1);
      addCopy(barrel, ".pkprefab", 10);
      addCopy(s_First, ".pkgraph", 1);
      addCopy(walk, ".pkgraph", 10);
      const pk::DocumentsToRecover found = pk::FindDocumentsToRecover(autosave, database);
      REQUIRE(found.scene);
      CHECK(found.scene->IsNull());
      CHECK(found.prefab == barrel);
      CHECK(found.graphs == std::vector{walk});
      // Left where it is, in case the source is put back.
      CHECK(std::filesystem::exists(autosave.GetPath(s_First, ".pkscene")));
   }
}


TEST_CASE("A document removes only its own recovery file", "[Editor][Autosave]") {
   const Project project;
   project.autosave.Write(s_Second, s_Extension, "another document");
   pk::AutosaveCopy copy(project.autosave, s_Extension);
   copy.Remove();
   copy.Write(s_First, "this document");
   copy.Remove();
   CHECK(project.autosave.Find(s_Extension) == std::vector{s_Second});
}


TEST_CASE("A document saved as another file moves its recovery file", "[Editor][Autosave]") {
   const Project project;
   pk::AutosaveCopy copy(project.autosave, s_Extension);
   copy.Write(s_Untitled, "text");

   SECTION("The old one goes, even if the text is the same") {
      copy.Write(s_First, "text");
      CHECK(project.autosave.Find(s_Extension) == std::vector{s_First});
      copy.Remove();
      CHECK(project.autosave.Find(s_Extension).empty());
   }

   SECTION("The old one stays until the new one is written") {
      std::filesystem::path blocker = project.GetPath(s_First);
      blocker += ".tmp";
      std::filesystem::create_directories(blocker);
      CHECK_THROWS_AS(copy.Write(s_First, "newer"), std::runtime_error);
      CHECK(project.autosave.Find(s_Extension) == std::vector{s_Untitled});

      std::filesystem::remove(blocker);
      copy.Write(s_First, "newer");
      CHECK(project.autosave.Find(s_Extension) == std::vector{s_First});
   }
}
