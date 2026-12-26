#pragma once

#include <string>
#include <string_view>

// The layout of the JSON files that the engine and its tools save.
//
// They are indented, so that they can be read, and so that version control shows what changed. But
// nlohmann, asked to indent, gives every element of every array a line of its own, and a scene is
// mostly vectors and rotations: a position would take five lines, and an entity would not fit on a
// screen. So an array of numbers is written on one line, as a person would write it. It is one value
// to whoever edits it, so a diff loses nothing by showing it whole.
namespace Pikzel {

// json, which is valid JSON text, with every array that holds only numbers put on one line:
// "[0.0, 1.0, 0.0]". The rest is unchanged, and so are the numbers as they are written.
std::string PutNumberArraysOnOneLine(std::string_view json);

// The text of a file holding json. Indented by three spaces, as in the engine's source, and ending
// with a newline, as text files conventionally do. A template, as files differ in which
// nlohmann::basic_json they are written with.
template<typename JsonType>
std::string
WriteJsonText(const JsonType& json) {
   return PutNumberArraysOnOneLine(json.dump(3)) + "\n";
}

}
