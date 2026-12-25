#pragma once

#include "PikzelEd/DocumentFile.h"

#include <cstdint>
#include <span>
#include <string>

namespace Pikzel {

class Toasts;

// How the editor and its panels tell the user that something else changed the file of
// a document they have open, and ask what to do about it (see DocumentFile).
//
// Nothing is asked when a change is noticed: a git checkout can change many files at once, and a
// question about each would be a pile of popups about files the user may not mean to save. They are
// told in a toast, the document shows a notice (the scene, in the menu bar), and the question is asked when it is saved.
enum class FileChangeAnswer : uint8_t {
   // Still waiting for one.
   None,
   Overwrite,
   Load,
   Cancel,
};

// Asks what to do with a document called name, which cannot be saved without losing what is in
// its file. Call every frame while waiting for an answer, in the same window; isRequested opens
// the popup, and is then cleared. The popup counts as cancelled if another takes its place.
FileChangeAnswer DrawFileChangePopup(bool& isRequested, const std::string& name, const DocumentFile& file);

// What is wrong with a document's file, and what saving the document will do about it. Empty if
// nothing is.
std::string DescribeFileChange(const DocumentFile& file);

// One or two lines saying what is wrong with the document's file, or nothing if nothing is.
void DrawFileChangeNotice(const DocumentFile& file);

// Says what was found about the files of the documents called names, in one toast however many there
// are. kind is what one is ("graph"). Nothing for no names, or for FileChange::None.
void ShowFileChangeToast(Toasts& toasts, FileChange change, const char* kind, std::span<const std::string> names);

}
