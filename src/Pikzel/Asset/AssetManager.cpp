#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"

#include <algorithm>
#include <exception>

namespace Pikzel {

namespace AssetDetail {

template<typename T>
void Slot<T>::Load(const std::filesystem::path& directory) {
   PKZL_PROFILE_SCOPE("Load asset");
   PKZL_PROFILE_ZONE_TEXT("{} {}", GetAssetTypeName(AssetTraits<T>::Type), id);
   try {
      if (directory.empty()) {
         throw std::runtime_error(std::format("Asset {} has not been added, and there is no asset directory to load it from", id));
      }
      asset = std::make_unique<const T>(ReadAssetFile<T>(directory, id));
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

}


AssetManager::AssetManager(const AssetManagerSettings& settings)
: m_Directory(settings.directory) {
   const uint32_t threadCount = std::max(settings.loaderThreadCount, 1u);
   m_Loaders.reserve(threadCount);
   for (uint32_t i = 0; i < threadCount; ++i) {
      m_Loaders.emplace_back([this](const std::stop_token stopToken) {
         PKZL_PROFILE_THREAD_NAME("Asset loader");
         RunLoader(stopToken);
      });
   }
}


AssetManager::~AssetManager() {
   // jthread's destructor would do this one thread at a time; asking them all first lets
   // them finish their current loads in parallel.
   for (std::jthread& loader : m_Loaders) {
      loader.request_stop();
   }
   m_Loaders.clear();

   // Loads still queued will never run. Handles may outlive the manager, so their slots are
   // failed rather than left loading forever, which would leave Wait() blocked.
   for (const std::weak_ptr<AssetDetail::SlotBase>& queued : m_Queue) {
      if (const std::shared_ptr<AssetDetail::SlotBase> slot = queued.lock()) {
         slot->error = std::format("Asset {} was not loaded: the asset manager was destroyed", slot->id);
         slot->Finish(AssetStatus::Failed);
      }
   }
}


void AssetManager::Invalidate(const AssetId id) {
   const std::scoped_lock lock(m_CacheMutex);
   m_Cache.erase(id);
   m_AddedAssets.erase(id);
}


std::shared_ptr<AssetDetail::SlotBase> AssetManager::FindSlot(const AssetId id) {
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


void AssetManager::Enqueue(const std::shared_ptr<AssetDetail::SlotBase>& slot) {
   {
      const std::scoped_lock lock(m_QueueMutex);
      m_Queue.push_back(slot);
      PKZL_PROFILE_PLOT("Assets queued", static_cast<int64_t>(m_Queue.size()));
   }
   m_QueueCondition.notify_one();
}


void AssetManager::RunLoader(const std::stop_token stopToken) {
   while (true) {
      std::shared_ptr<AssetDetail::SlotBase> slot;
      {
         std::unique_lock lock(m_QueueMutex);
         // Returns false if stop was requested while waiting.
         if (!m_QueueCondition.wait(lock, stopToken, [this] {
                return !m_Queue.empty();
             })) {
            return;
         }
         slot = m_Queue.front().lock();
         m_Queue.pop_front();
         PKZL_PROFILE_PLOT("Assets queued", static_cast<int64_t>(m_Queue.size()));
      }
      // Null if every handle to it went before its turn came: nobody wants it any more.
      if (slot) {
         slot->Load(m_Directory);
      }
   }
}

}
