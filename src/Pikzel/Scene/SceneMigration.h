#pragma once

#include "Pikzel/Core/FieldSerialization.h"

#include <string>
#include <vector>

// Upgrading scene files saved by older versions of the engine, as they are loaded.
//
// When the saved form of a component changes in a way that a default value cannot cover (a field is
// renamed, or two fields become one), the scene format's version is incremented (see
// SceneSerializer.cpp), and the old form is rewritten into the new one here. It happens once, on the
// parsed JSON, before any component is read. So the rest of the loader knows only the current form,
// and a loaded scene is saved in it.
//
// Prefabs are saved as scenes, so their files are upgraded in the same way. So are the lists of
// overrides that prefab instances keep, which name fields.
//
// Like GraphMigration.h, this works on JSON, and so is only for code that links nlohmann/json.
namespace Pikzel {

// Rewrites a parsed scene file of an older version into the current form. One that is already
// current, or is not a scene file at all, is left as it is, as is any value of the wrong type: the
// loader reports those.
//
// Returns a sentence for each thing that could not be carried over exactly, for the log.
std::vector<std::string> MigrateScene(Json& document);

}
