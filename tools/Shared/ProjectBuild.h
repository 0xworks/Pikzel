#pragma once

namespace Pikzel {

class AssetDatabase;
class ScriptBuilder;

// Brings a project up to date, for the tools' --build: compiles what has changed among its assets,
// on every core, and builds its scripts, if it has any. Returns whether every asset is compiled and
// the scripts built, with the reasons logged if not. database must have been refreshed.
bool BuildProject(AssetDatabase& database, ScriptBuilder& builder);

}
