#pragma once

#include "Pikzel/Asset/AssetId.h"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace Pikzel {

class AssetDatabase;

// What has become of an open document's file since the document was last loaded from it or saved
// to it, and so what the editor should do.
enum class FileChange : uint8_t {
   // The file holds what the document was loaded from or saved as: it can be written.
   None,
   // The file changed and the document has no unsaved edits: replace the document with the file.
   Reload,
   // The file changed and the document has unsaved edits: ask which to keep before writing it.
   Conflict,
   // The file is gone: keep the document, as unsaved, since saving it writes the file again.
   Missing,
   // The file changed to something that cannot be read or parsed, such as one half written or with
   // merge conflict markers: keep the document, and ask before writing over the file.
   Unreadable,
};

// The file of a document open in the editor: notices when something else changes it, such as a text
// editor or a git checkout, so that saving the document does not silently undo that change.
//
// It remembers the text the document was loaded from or saved as, and compares the file with that.
// Modification times would be cheaper to compare, but git rewrites files with the contents they
// already had, and the editor's own saves change the time too. A hash would save the memory, but
// these files are small, and the text itself cannot collide. Line endings are ignored: git may
// convert them on checkout, and in JSON, which these files are, they mean nothing.
//
// Checking when the editor's window regains the focus is not enough, as a file can change while the
// editor has it, so a document checks its file again just before saving.
class DocumentFile {
public:
   // Turns the file's text into a document, and keeps it for the caller. Throws if it cannot.
   using Parse = std::function<void(const std::string& text)>;

   // Reads the file and has parse make a document of it, which counts as the document from then on.
   // Throws std::runtime_error naming the file, and changes nothing, if either fails.
   void Load(const std::filesystem::path& path, const Parse& parse);

   // Writes text to the file, whatever the file holds now, creating its folder if that is gone
   // too. Throws std::runtime_error, and changes nothing, if it cannot.
   void Write(const std::filesystem::path& path, std::string text);

   // Compares the file with what was last loaded or written, parsing it if it differs. After
   // Reload, the caller must replace its document with what parse made, as the file is taken to
   // be what the document holds. After anything else, it must ignore what parse made, if anything.
   FileChange Check(const std::filesystem::path& path, bool hasUnsavedEdits, const Parse& parse);

   // What the last Check found, until the document is next loaded or written. Never Reload, which
   // leaves nothing to be done.
   FileChange GetChange() const;
   // Why the file could not be read or parsed, if the change is Unreadable.
   const std::string& GetProblem() const;

private:
   // The text last loaded or written, without carriage returns.
   std::string m_Text;
   FileChange m_Change = FileChange::None;
   std::string m_Problem;
};

// Changes path, the file of an open document, to where the file now is, if it has been moved with
// its .meta file, which holds the document's source id. Every document does this before it checks its
// file: otherwise the file would be taken for deleted, and saving would write a second copy where it
// used to be.
//
// A document whose file is still there keeps it, whatever the database says of the id: if the file
// was copied along with its .meta, the id may now be the copy's (see AssetDatabase::Refresh).
void FollowMovedFile(const AssetDatabase& database, AssetId sourceId, std::filesystem::path& path);

}
