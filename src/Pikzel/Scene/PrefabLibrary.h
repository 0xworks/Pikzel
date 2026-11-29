#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Scene/Scene.h"

#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace Pikzel {

class AssetManager;
class ComponentRegistry;

// Prefabs loaded as Scenes (see Prefab.h), by asset id, for making instances of them: the editor,
// placing them and keeping its scene's instances up to date, and gameplay, spawning them while the
// game runs (see ScriptSystem). A compiled prefab is the text of its file (PrefabAsset), so each is
// read into a Scene once, when it is first wanted, and kept, rather than read again for every
// instance.
//
// The editor relies on what is kept being the version of each prefab its scene's instances were
// last updated from, which is what their overrides are found against (RecordPrefabOverrides). So
// when a prefab is compiled again the editor takes the old version out (Take), records each
// instance's overrides against it, and only then has the new version loaded and applied. Keeping
// the old version rather than asking the asset manager for it again is what makes that possible:
// the manager has only the new file by then.
//
// A prefab that fails to load is reported once, and not tried again until it is taken (as when it
// is compiled again) or the library is cleared.
class PrefabLibrary {
public:
   // assets and components must outlive the library.
   PrefabLibrary(AssetManager& assets, const ComponentRegistry& components);

   // The prefab with id prefab, loading it (and waiting for it) the first time; null if it cannot
   // be loaded. The pointer stays valid until the prefab is taken or the library is cleared.
   const Scene* Find(AssetId prefab);

   // Removes the prefab and returns the version held, if one was loaded.
   std::optional<Scene> Take(AssetId prefab);

   // Holds prefab as the version of the prefab the scene's instances follow, in place of any
   // held: used when the editor itself has just written the prefab (made or applied it), whose
   // instances it has already updated, so that the compile that follows finds them up to date.
   void Set(AssetId id, Scene prefab);

   bool Contains(AssetId prefab) const;

   void Clear();

private:
   AssetManager& m_Assets;
   const ComponentRegistry& m_Components;
   std::unordered_map<AssetId, Scene> m_Prefabs;
   std::unordered_set<AssetId> m_Failed;
};

}
