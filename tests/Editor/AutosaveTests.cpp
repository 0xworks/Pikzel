#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Guid.h"
#include "PikzelEd/Autosave.h"
#include "TemporaryDirectory.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <format>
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
   CHECK(copy.Read(s_First, project.file) == "good");

   // The text was not written, so the next auto-save tries it again.
   std::filesystem::remove(blocker);
   copy.Write(s_First, "newer");
   CHECK(copy.Read(s_First, project.file) == "newer");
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
   REQUIRE(copy.Read(s_First, project.file) == "recovered");

   SECTION("Adopted, it is this document's") {
      copy.Adopt(s_First, "recovered");
      Project::WriteText(path, "marker");
      copy.Write(s_First, "recovered");
      CHECK(Project::ReadText(path) == "marker");
      copy.Write(s_First, "changed");
      CHECK(Project::ReadText(path) == "changed");
      copy.Remove();
      CHECK_FALSE(std::filesystem::exists(path));
   }

   SECTION("Not adopted, as when recovering failed, it is left") {
      copy.Remove();
      CHECK(Project::ReadText(path) == "recovered");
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
