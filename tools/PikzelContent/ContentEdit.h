#pragma once

#include "PikzelContent/FieldPath.h"

#include <string>
#include <string_view>
#include <vector>

// The changes that can be asked for, of any file. What each comes to is for the kind of file to say:
// see SceneEditor (SceneContent.h) and GraphContentEditor (GraphContent.h).
namespace Pikzel {

struct ContentEdit {
   enum class Kind {
      Set,
      Add,
      Remove,
   };

   Kind kind = Kind::Set;
   ContentTarget target;
   // For Set, the value. For Add, what else has to be said of the thing added, or empty: an entity's
   // parent, or the type of a node or of a graph's input.
   std::string value;
};

struct ScriptedEdit {
   int line = 0;
   ContentEdit edit;
};

// Reads a script of changes, one to a line: "set <target> <value>", "add <target> [<parent or
// type>]" or "remove <target>". A target or parent with spaces in it is in double quotes. A value is
// the rest of its line, as it is. Blank lines, and those starting with '#', are skipped. Throws
// std::runtime_error, with the line's number, for any other line.
std::vector<ScriptedEdit> ParseEditScript(std::string_view text);

}
