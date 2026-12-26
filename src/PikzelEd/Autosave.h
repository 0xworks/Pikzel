#pragma once

#include "Pikzel/Asset/AssetId.h"

#include <chrono>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Pikzel {

class AssetDatabase;

// The recovery files auto-save keeps for documents with unsaved changes (the scene, the prefab
// editor's prefab, and open graphs), so that a crash, or the power going, loses at most the last
// few minutes of work.
//
// Auto-save writes a copy of a document, never the document's own file. Saving over the file on
// a timer would take the choice away from the user: Discard in the unsaved-changes prompt could
// no longer discard, an experiment could not be abandoned by closing without saving, and every
// few minutes the file would be compiled again and show up as changed in version control. A
// copy keeps all of that as it was, and only matters when the editor did not close normally.
//
// Copies are kept in the project's Library/Autosave, which, like the rest of Library, is
// generated, and is not meant to be in version control. Each document has one, named by its
// source id, so that it follows the file through renames (the id is in the file's .meta), with
// the file's extension, so that it is clear what each holds. A scene never saved has one named
// Untitled. This class only names, writes, finds and removes them. AutosaveCopy keeps track of one
// document's, AutosaveTimer says when to write them, and FindDocumentsToRecover which documents to
// open for them when the project opens (see "Auto-save" in docs/Editor.md).
class Autosave {
public:
   // projectDirectory is the project's root, the parent of Library.
   explicit Autosave(const std::filesystem::path& projectDirectory);

   // The recovery file for the source with id sourceId, whose files have the given extension
   // (".pkscene", say). A null id is for a scene never saved.
   std::filesystem::path GetPath(AssetId sourceId, std::string_view extension) const;

   // Writes text as a recovery file, through a temporary file, so that a crash while writing
   // leaves the previous copy intact (see Filesystem::WriteFile). Throws std::runtime_error if it
   // cannot be written.
   void Write(AssetId sourceId, std::string_view extension, std::string_view text) const;

   // Removes a recovery file, if there is one. A file that cannot be removed is logged: at worst
   // it is recovered by mistake later, and that can be undone.
   void Remove(AssetId sourceId, std::string_view extension) const;

   // Renames a recovery file, if there is one, to a name of its own beside it, and logs that, so that
   // another can be written without losing it. It is then the user's to deal with: Find no longer
   // lists it. Throws std::runtime_error if it cannot be renamed.
   void SetAside(AssetId sourceId, std::string_view extension) const;

   // The text of the recovery file, if there is one that was written after file, the source's
   // own, was last changed. A recovery file older than the source's file is out of date (the file
   // was saved by another program, or came from version control), so it is removed and logged
   // rather than recovered. file is ignored for a scene never saved. Throws std::runtime_error if
   // a recovery file is there but cannot be read.
   std::optional<std::string> Read(AssetId sourceId, std::string_view extension, const std::filesystem::path& file) const;

   // The sources with recovery files of the given extension, the most recently written first: the
   // first is the document being worked on when the editor last stopped without closing normally.
   // A null id is the untitled scene's.
   std::vector<AssetId> Find(std::string_view extension) const;

private:
   std::filesystem::path m_Directory;
};

// One document's recovery file: which one it wrote, or recovered from, and what that holds.
//
// Writing compares the text with what was written last, so a document is written again only
// when it has changed since, whether or not its undo history moved (undoing and then redoing
// changes nothing). Remove removes only the file this document wrote or recovered, never another
// document's, which is left for when that one is opened. Nor is such a file written over: one that
// failed to recover, or an untitled scene's from before, may be the only copy of that work, so it
// is set aside first (see Autosave::SetAside).
class AutosaveCopy {
public:
   // extension is the document's files' (see Autosave::GetPath). autosave must outlive this.
   AutosaveCopy(const Autosave& autosave, std::string_view extension);

   // Brings the recovery file for sourceId, the document's source id, up to date with the document:
   // writes the text serialize gives if the document has unsaved changes (isModified), and removes
   // the file if it has none, such as once they are undone. file is the document's own. If something
   // else has changed that since the recovery file was written, the recovery file is written again
   // even with the same text, as it would be taken for out of date otherwise (see Autosave::Read).
   // Throws what serialize throws, or std::runtime_error if the file cannot be written, leaving any
   // earlier one.
   void Update(AssetId sourceId, const std::filesystem::path& file, bool isModified, const std::function<std::string()>& serialize);

   // Writes text as the recovery file for the source with id sourceId, unless it already holds
   // it. If a recovery file for another id was written before (the document has been saved as
   // another file since), that one is then removed. Throws std::runtime_error, leaving any earlier
   // file, if it cannot be written.
   void Write(AssetId sourceId, std::string text);

   // Removes the recovery file this wrote or recovered from, if any: once the document is saved,
   // its changes are discarded, or the editor closes normally.
   void Remove();

   // If sourceId has a recovery file newer than file (see Autosave::Read), has apply make its text the
   // document's contents, as unsaved changes, and takes it as this one's: it is then removed when
   // this is, and not written again until the document changes. Returns whether there was one. Throws
   // what apply throws, or std::runtime_error if the file cannot be read, leaving it for the user.
   bool Recover(AssetId sourceId, const std::filesystem::path& file, const std::function<void(const std::string& text)>& apply);

   // The path of the recovery file for sourceId, for telling the user where it is.
   std::filesystem::path GetPath(AssetId sourceId) const;

private:
   const Autosave& m_Autosave;
   std::string m_Extension;
   // The source whose recovery file this wrote or recovered from, and its text.
   std::optional<AssetId> m_SourceId;
   std::string m_Text;
};

// When the documents with unsaved changes are next to be auto-saved.
class AutosaveTimer {
public:
   using TimePoint = std::chrono::steady_clock::time_point;

   // A couple of minutes, as Blender does by default: little enough work to lose, and writing a
   // scene that often costs nothing noticeable.
   static constexpr std::chrono::seconds Interval{120};

   // The first is due an interval after now.
   explicit AutosaveTimer(TimePoint now);

   // Whether to auto-save now, in which case the next is due an interval later. While an edit is
   // under way, such as a drag, it is put off only until the edit ends, as the edit is not recorded
   // yet.
   bool IsDue(TimePoint now, bool isEditUnderWay);

private:
   TimePoint m_Last;
};

// What to open when the project does, as it has recovery files, which opening it recovers.
struct DocumentsToRecover {
   // The scene with the newest one: what was being worked on when the editor last stopped without
   // closing normally. Null for the untitled scene, and empty if no scene has one.
   std::optional<AssetId> scene;
   // The prefab with the newest one, as the prefab editor holds one at a time.
   std::optional<AssetId> prefab;
   // Every graph with one, the newest first.
   std::vector<AssetId> graphs;
};

// Finds the documents of the project with recovery files. Those whose sources have been deleted since
// are passed over.
DocumentsToRecover FindDocumentsToRecover(const Autosave& autosave, const AssetDatabase& database);

}
