#include "Pikzel/Core/Filesystem.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/DocumentFile.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace pk = Pikzel;

namespace {

// A document open in an editor, as the editor and its panels keep theirs. Its text is anything
// without a merge conflict marker, which stands for whatever a real file's parser would reject.
struct OpenDocument {
   TemporaryDirectory directory{"DocumentFile"};
   std::filesystem::path path = directory.GetPath() / "Walk.pkgraph";
   pk::DocumentFile file;
   std::string text;
   std::string savedText;

   OpenDocument() {
      WriteOutside("walk\nrun\n");
      file.Load(path, MakeParser(text));
      savedText = text;
   }

   static pk::DocumentFile::Parse MakeParser(std::string& parsed) {
      return [&parsed](const std::string& contents) {
         if (contents.contains("<<<<<<<")) {
            throw std::runtime_error("unexpected '<'");
         }
         parsed = contents;
      };
   }

   // Changes the file as another program would.
   void WriteOutside(const std::string_view contents) const {
      pk::Filesystem::WriteFile(path, std::as_bytes(std::span(contents)));
   }

   std::string ReadFile() const {
      const std::vector<std::byte> contents = pk::Filesystem::ReadBinaryFile(path);
      return std::string(reinterpret_cast<const char*>(contents.data()), contents.size());
   }

   pk::FileChange Check() {
      std::string loaded;
      const pk::FileChange change = file.Check(path, text != savedText, MakeParser(loaded));
      if (change == pk::FileChange::Reload) {
         text = loaded;
         savedText = loaded;
      }
      return change;
   }

   // Saves unless the user would have to be asked first. Returns whether it saved.
   bool Save() {
      const pk::FileChange change = Check();
      if (change != pk::FileChange::None && change != pk::FileChange::Missing) {
         return false;
      }
      file.Write(path, text);
      savedText = text;
      return true;
   }
};

}


TEST_CASE("A file nothing else has changed can be saved over", "[Editor][DocumentFile]") {
   OpenDocument document;
   CHECK(document.Check() == pk::FileChange::None);
   document.text = "edited";
   CHECK(document.Check() == pk::FileChange::None);
   CHECK(document.Save());
   CHECK(document.ReadFile() == "edited");
}


TEST_CASE("A changed file is loaded again if there are no unsaved edits", "[Editor][DocumentFile]") {
   OpenDocument document;
   document.WriteOutside("jump");
   CHECK(document.Check() == pk::FileChange::Reload);
   CHECK(document.text == "jump");
   // The document is what the file holds now, so there is nothing left to deal with.
   CHECK(document.file.GetChange() == pk::FileChange::None);
   CHECK(document.Check() == pk::FileChange::None);
   document.text = "jump higher";
   CHECK(document.Save());
}


// As the editor does when saving a scene, which it cannot load again until its prefabs are compiled.
TEST_CASE("A file checked as if there were edits can still be loaded by a later check", "[Editor][DocumentFile]") {
   OpenDocument document;
   document.WriteOutside("jump");
   std::string ignored;
   CHECK(document.file.Check(document.path, true, OpenDocument::MakeParser(ignored)) == pk::FileChange::Conflict);
   CHECK(document.text == "walk\nrun\n");
   CHECK(document.Check() == pk::FileChange::Reload);
   CHECK(document.text == "jump");
   CHECK(document.file.GetChange() == pk::FileChange::None);
}


TEST_CASE("A changed file is asked about if there are unsaved edits", "[Editor][DocumentFile]") {
   OpenDocument document;
   document.text = "edited";
   document.WriteOutside("jump");
   CHECK(document.Check() == pk::FileChange::Conflict);
   CHECK(document.file.GetChange() == pk::FileChange::Conflict);
   // It goes on being asked about, and neither side is lost meanwhile.
   CHECK_FALSE(document.Save());
   CHECK_FALSE(document.Save());
   CHECK(document.text == "edited");
   CHECK(document.ReadFile() == "jump");

   SECTION("Overwriting the file") {
      document.file.Write(document.path, document.text);
      CHECK(document.ReadFile() == "edited");
      CHECK(document.file.GetChange() == pk::FileChange::None);
      CHECK(document.Check() == pk::FileChange::None);
   }
   SECTION("Loading the file") {
      document.file.Load(document.path, OpenDocument::MakeParser(document.text));
      CHECK(document.text == "jump");
      CHECK(document.file.GetChange() == pk::FileChange::None);
      CHECK(document.Check() == pk::FileChange::None);
   }
   SECTION("Undoing the edits") {
      document.text = document.savedText;
      CHECK(document.Check() == pk::FileChange::Reload);
      CHECK(document.text == "jump");
   }
   SECTION("The file being put back as it was") {
      document.WriteOutside("walk\nrun\n");
      CHECK(document.Save());
      CHECK(document.ReadFile() == "edited");
   }
}


TEST_CASE("A file written again with the same contents has not changed", "[Editor][DocumentFile]") {
   OpenDocument document;
   document.text = "edited";
   SECTION("Only its time is different") {
      std::filesystem::last_write_time(document.path, std::filesystem::file_time_type::clock::now() + std::chrono::hours(1));
   }
   SECTION("Its line endings were converted") {
      document.WriteOutside("walk\r\nrun\r\n");
   }
   CHECK(document.Check() == pk::FileChange::None);
}


TEST_CASE("The editor's own save is not an outside change", "[Editor][DocumentFile]") {
   OpenDocument document;
   // Line endings of its own are ignored too, when comparing, but are written as they are.
   document.text = "edited\r\ntwice";
   REQUIRE(document.Save());
   CHECK(document.ReadFile() == "edited\r\ntwice");
   CHECK(document.Check() == pk::FileChange::None);
   // Not even when what the file held first comes to be what is unsaved.
   document.text = "walk\nrun\n";
   CHECK(document.Check() == pk::FileChange::None);
   // The file going back to what it held before that save is one.
   document.WriteOutside("walk\nrun\n");
   CHECK(document.Check() == pk::FileChange::Conflict);
}


TEST_CASE("A deleted file is missing until it is saved or comes back", "[Editor][DocumentFile]") {
   OpenDocument document;
   SECTION("With no edits, saving writes it again") {
      std::filesystem::remove(document.path);
      CHECK(document.Check() == pk::FileChange::Missing);
      CHECK(document.file.GetChange() == pk::FileChange::Missing);
      CHECK(document.Save());
      CHECK(document.ReadFile() == document.text);
      CHECK(document.file.GetChange() == pk::FileChange::None);
   }
   SECTION("Saving creates its folder too") {
      document.path = document.directory.GetPath() / "Graphs" / "Walk.pkgraph";
      document.text = "edited";
      CHECK(document.Check() == pk::FileChange::Missing);
      CHECK(document.Save());
      CHECK(document.ReadFile() == "edited");
   }
   SECTION("Coming back the same") {
      std::filesystem::remove(document.path);
      CHECK(document.Check() == pk::FileChange::Missing);
      document.WriteOutside("walk\nrun\n");
      CHECK(document.Check() == pk::FileChange::None);
   }
   SECTION("Coming back different") {
      std::filesystem::remove(document.path);
      CHECK(document.Check() == pk::FileChange::Missing);
      document.WriteOutside("jump");
      CHECK(document.Check() == pk::FileChange::Reload);
      CHECK(document.text == "jump");
   }
}


TEST_CASE("A file that cannot be parsed is never loaded or saved over unasked", "[Editor][DocumentFile]") {
   constexpr std::string_view conflicted = "<<<<<<< HEAD\nwalk\n=======\njump\n>>>>>>> other\n";
   OpenDocument document;
   SECTION("With no edits") {}
   SECTION("With edits") {
      document.text = "edited";
   }
   const std::string open = document.text;
   document.WriteOutside(conflicted);
   CHECK(document.Check() == pk::FileChange::Unreadable);
   CHECK(document.file.GetProblem() == "unexpected '<'");
   CHECK_FALSE(document.Save());
   CHECK(document.text == open);
   CHECK(document.ReadFile() == conflicted);
   CHECK_THROWS_AS(document.file.Load(document.path, OpenDocument::MakeParser(document.text)), std::runtime_error);
   CHECK(document.file.GetChange() == pk::FileChange::Unreadable);

   // Resolving the conflict makes it an ordinary change.
   document.WriteOutside("jump");
   CHECK(document.Check() == (open == "edited" ? pk::FileChange::Conflict : pk::FileChange::Reload));
   CHECK(document.file.GetProblem().empty());
}


TEST_CASE("Something that is not a file is unreadable, not missing", "[Editor][DocumentFile]") {
   OpenDocument document;
   std::filesystem::remove(document.path);
   std::filesystem::create_directory(document.path);
   CHECK(document.Check() == pk::FileChange::Unreadable);
   CHECK_FALSE(document.file.GetProblem().empty());
}


TEST_CASE("A file changed between the last check and the save is not saved over", "[Editor][DocumentFile]") {
   OpenDocument document;
   document.text = "edited";
   REQUIRE(document.Check() == pk::FileChange::None);
   document.WriteOutside("jump");
   CHECK_FALSE(document.Save());
   CHECK(document.ReadFile() == "jump");
}


TEST_CASE("A failed save still leaves the file to be compared with what was saved last", "[Editor][DocumentFile]") {
   OpenDocument document;
   // A folder in the way of the temporary file the save is written to first.
   std::filesystem::path temporary = document.path;
   temporary += ".tmp";
   std::filesystem::create_directory(temporary);
   document.text = "edited";
   CHECK_THROWS_AS(document.Save(), std::runtime_error);
   CHECK(document.Check() == pk::FileChange::None);
   std::filesystem::remove(temporary);
   CHECK(document.Save());
}


TEST_CASE("An open document follows its file when it is moved", "[Editor][DocumentFile]") {
   const TemporaryDirectory directory("FollowMovedFile");
   const std::filesystem::path assets = directory.GetPath() / "Assets";
   std::filesystem::create_directories(assets / "Moved");
   const auto write = [](const std::filesystem::path& file) {
      pk::Filesystem::WriteFile(file, std::as_bytes(std::span(std::string_view("{}"))));
   };
   const std::filesystem::path original = assets / "Walk.pkgraph";
   const std::filesystem::path moved = assets / "Moved" / "Stroll.pkgraph";
   write(original);
   write(assets / "Run.pkgraph");
   pk::AssetDatabase database(directory.GetPath());
   database.Refresh();
   const pk::AssetId id = database.ReadOrCreateSourceId(original);
   std::filesystem::path path = original;
   const auto move = [&] {
      std::filesystem::rename(original, moved);
      std::filesystem::rename(assets / "Walk.pkgraph.meta", assets / "Moved" / "Stroll.pkgraph.meta");
   };

   SECTION("Not moved, it stays") {
      pk::FollowMovedFile(database, id, path);
      CHECK(path == original);
   }

   SECTION("Moved, and found by a refresh") {
      move();
      database.Refresh();
      pk::FollowMovedFile(database, id, path);
      CHECK(path == moved);
   }

   SECTION("Moved, but not refreshed yet") {
      move();
      pk::FollowMovedFile(database, id, path);
      CHECK(path == moved);
      CHECK(database.FindSourceFile(id) == moved);
   }

   SECTION("Moved, and the editor was told, but not refreshed yet") {
      move();
      path = moved;
      pk::FollowMovedFile(database, id, path);
      CHECK(path == moved);
   }

   SECTION("Moved without its .meta, it is not known to be the same file") {
      std::filesystem::rename(original, moved);
      pk::FollowMovedFile(database, id, path);
      CHECK(path == original);
      database.Refresh();
      pk::FollowMovedFile(database, id, path);
      CHECK(path == original);
   }

   SECTION("Deleted, it is written again where it was") {
      std::filesystem::remove(original);
      pk::FollowMovedFile(database, id, path);
      CHECK(path == original);
   }

   SECTION("Copied with its .meta, the document stays with the original") {
      // The copy comes first by name, so the refresh leaves the id with it.
      const std::filesystem::path copy = assets / "Copy of Walk.pkgraph";
      std::filesystem::copy_file(original, copy);
      std::filesystem::copy_file(assets / "Walk.pkgraph.meta", assets / "Copy of Walk.pkgraph.meta");
      database.Refresh();
      REQUIRE(database.FindSourceFile(id) == copy);
      pk::FollowMovedFile(database, id, path);
      CHECK(path == original);
   }

   SECTION("A document never saved has nothing to follow") {
      path.clear();
      pk::FollowMovedFile(database, {}, path);
      CHECK(path.empty());
   }
}
