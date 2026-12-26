#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/PackFile.h"
#include "Pikzel/Core/Profiler.h"

#include <exception>

namespace Pikzel {

namespace AssetDetail {

template<typename T>
void
Slot<T>::Load(const std::filesystem::path& directory, const PackFile* pack) {
   PKZL_PROFILE_SCOPE("Load asset");
   PKZL_PROFILE_ZONE_TEXT("{} {}", GetAssetTypeName(AssetTraits<T>::Type), id);
   try {
      if (pack) {
         asset = std::make_unique<const T>(ReadAssetFile<T>(*pack, id));
      } else if (!directory.empty()) {
         asset = std::make_unique<const T>(ReadAssetFile<T>(directory, id));
      } else {
         throw std::runtime_error(std::format("Asset {} has not been added, and there is no asset directory or pack to load it from", id));
      }
      Finish(AssetStatus::Loaded);
   } catch (const std::exception& e) {
      error = e.what();
      PKZL_CORE_LOG_ERROR("{}", error);
      Finish(AssetStatus::Failed);
   }
}


// Slot<T>::Load is defined here, so the slots are instantiated here for every asset type.
template struct Slot<TextureAsset>;
template struct Slot<MaterialAsset>;
template struct Slot<MeshAsset>;
template struct Slot<ModelAsset>;
template struct Slot<EnvironmentAsset>;
template struct Slot<SkeletonAsset>;
template struct Slot<ClipAsset>;
template struct Slot<AnimationGraphAsset>;
template struct Slot<BoneMaskAsset>;
template struct Slot<RagdollAsset>;
template struct Slot<SceneAsset>;
template struct Slot<PrefabAsset>;
template struct Slot<AudioClipAsset>;
template struct Slot<FontAsset>;
template struct Slot<CollisionMeshAsset>;

}


AssetManager::AssetManager(const AssetManagerSettings& settings, JobPool& jobs)
: m_Directory(settings.directory)
, m_Jobs(jobs)
, m_Loads(jobs) {
   if (!settings.pack.empty()) {
      if (!settings.directory.empty()) {
         throw std::runtime_error("An asset manager reads from a directory or a pack, not both");
      }
      m_Pack = std::make_unique<const PackFile>(settings.pack);
   }
}


AssetManager::~AssetManager() {
   // m_Loads, destroyed first of the members, then waits for the loads.
   m_StopSource.request_stop();
}


void
AssetManager::Invalidate(const AssetId id) {
   const std::scoped_lock lock(m_CacheMutex);
   m_Cache.erase(id);
   m_AddedAssets.erase(id);
}


std::shared_ptr<AssetDetail::SlotBase>
AssetManager::FindSlot(const AssetId id) {
   const std::scoped_lock lock(m_CacheMutex);
   const auto found = m_Cache.find(id);
   if (found == m_Cache.end()) {
      return nullptr;
   }
   std::shared_ptr<AssetDetail::SlotBase> slot = found->second.lock();
   if (!slot) {
      // The asset was freed when its last handle went. Erasing here, as entries are found
      // expired, keeps the cache from growing without needing a separate clean-up pass.
      m_Cache.erase(found);
   }
   return slot;
}


void
AssetManager::StartLoad(const std::shared_ptr<AssetDetail::SlotBase>& slot) {
   if (m_Jobs.GetThreadCount() == 0) {
      slot->Load(m_Directory, m_Pack.get());
      return;
   }
   PKZL_PROFILE_PLOT("Assets queued", m_QueuedCount.fetch_add(1) + 1);
   // The job holds what it needs by value, apart from the count, which the destructor's wait
   // keeps alive. The slot is held weakly, so that a load nobody wants any more is skipped.
   m_Loads.Run([this, weakSlot = std::weak_ptr(slot), directory = m_Directory, pack = m_Pack.get(), stopToken = m_StopSource.get_token()] {
      PKZL_PROFILE_PLOT("Assets queued", m_QueuedCount.fetch_sub(1) - 1);
      // Null if every handle to it went before its turn came: nobody wants it any more.
      const std::shared_ptr<AssetDetail::SlotBase> lockedSlot = weakSlot.lock();
      if (!lockedSlot) {
         return;
      }
      if (stopToken.stop_requested()) {
         lockedSlot->error = std::format("Asset {} was not loaded: the asset manager was destroyed", lockedSlot->id);
         lockedSlot->Finish(AssetStatus::Failed);
         return;
      }
      lockedSlot->Load(directory, pack);
   });
}

}
