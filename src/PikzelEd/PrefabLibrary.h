#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Scene/Scene.h"

#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace Pikzel {

class AssetManager;
class ComponentRegistry;

// The prefabs the editor's scene has instances of, loaded as Scenes (see Scene/Prefab.h).
//
// The library holds the version of each prefab that the scene's instances were last updated
// from, which is what their overrides are found against (RecordPrefabOverrides). So when a prefab
// is compiled again the editor takes the old version out (Take), records each instance's overrides
// against it, and only then has the new version loaded and applied. Keeping the old version
// rather than asking the asset manager for it again is what makes that possible: the manager has
// only the new file by then.
//
// A prefab that fails to load is reported once, and its instances are left as they are, until the
// prefab is compiled again (Take forgets the failure too).
class PrefabLibrary {
public:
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
