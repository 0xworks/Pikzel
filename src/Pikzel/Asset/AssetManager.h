#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/JobGroup.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <unordered_map>
#include <utility>

// Loading assets at run time.
//
// The asset manager loads compiled assets (see AssetFile.h) by id, in the background, and
// shares each loaded asset between everything that asked for it. It is part of the
// runtime: it knows nothing about source files, .meta files or importing (that is the
// asset database's job, in tools and the editor), and needs no GPU. The editor points it at
// the project's compiled asset cache, a folder of files; a packaged game points it at the
// one pack file that holds the same files (see Core/PackFile.h). Nothing else about loading
// differs between the two.
//
// Lifetime
// --------
// Load<T> returns an AssetHandle<T> straight away. Behind every handle to the same asset
// is one shared slot, holding the load's status and, once loaded, the asset. The slot is
// owned jointly by every handle to it, which is exactly what std::shared_ptr is for: the
// asset stays in memory while anything holds a handle, and is freed when the last handle
// goes. The manager's cache only holds std::weak_ptrs, so it never keeps an asset alive by
// itself, and asking for an asset that is still loaded, or still loading, shares the
// existing slot instead of loading it again.
//
// Threading
// ---------
// Each load is a job on a background job pool (see Core/JobPool.h) that the program owns
// and gives the manager: a pool kept apart from frame work, since a load blocks on file
// I/O. Reading a file and checking its contents is independent per asset, so loads simply
// run in parallel; the only shared state is the cache, guarded by a mutex. A slot's status
// is an atomic, written by the job once the asset is complete (release) and read by the
// handles (acquire), so a handle that sees Loaded also sees the whole asset. A loaded asset
// never changes, so any number of threads may read it without locking.
//
// A load's job holds its slot weakly, so a load whose handles have all gone before its
// turn comes is skipped, and asking for an asset and dropping the handle before it loads
// costs almost nothing.
//
// With a pool of no workers, Load reads the asset straight away, on the calling thread, as
// JobPool::Async does: there is no thread to run it later.
//
// Shutdown
// --------
// The manager's loads are a JobGroup, and it owns a std::stop_source whose token every load
// holds. Its destructor requests the stop, then waits for the group: the load running on
// each worker finishes, and the loads still queued see the stop and fail their slots rather
// than read their files. (They are failed, not left loading, because handles may outlive
// the manager, and a slot left loading would block Wait forever.) While it waits, the
// destroying thread helps run the queued loads, and possibly other jobs on the same pool.
namespace Pikzel {

class PackFile;

enum class AssetStatus : uint8_t {
   Loading,
   Loaded,
   Failed,
};

namespace AssetDetail {

// What every handle to one asset shares. The type-independent part, which the manager's
// cache and load jobs work with.
struct SlotBase {
   SlotBase(const AssetId assetId, const AssetType assetType)
   : id(assetId)
   , type(assetType) {}

   virtual ~SlotBase() = default;

   SlotBase(const SlotBase&) = delete;
   SlotBase& operator=(const SlotBase&) = delete;

   // Reads the asset from its compiled file: from pack if there is one, otherwise from under
   // directory. Called by a load job.
   virtual void Load(const std::filesystem::path& directory, const PackFile* pack) = 0;

   // Publishes the outcome of a load and wakes any thread waiting for it.
   void Finish(const AssetStatus outcome) {
      status.store(outcome, std::memory_order_release);
      status.notify_all();
   }

   const AssetId id;
   const AssetType type;
   std::atomic<AssetStatus> status = AssetStatus::Loading;
   // Set before status becomes Failed, and not changed afterwards.
   std::string error;
};


template<typename T>
struct Slot : SlotBase {
   explicit Slot(const AssetId assetId)
   : SlotBase(assetId, AssetTraits<T>::Type) {}

   void Load(const std::filesystem::path& directory, const PackFile* pack) override;

   // Set before status becomes Loaded, and not changed afterwards.
   std::unique_ptr<const T> asset;
};

}


// A shared reference to an asset of type T, which may still be loading.
//
// Handles are cheap to copy: copying one shares the same asset. A default-constructed
// handle refers to nothing (IsNull). All functions may be called from any thread.
template<typename T>
class AssetHandle {
public:
   AssetHandle() = default;

   bool IsNull() const {
      return m_Slot == nullptr;
   }

   AssetId GetId() const {
      return m_Slot ? m_Slot->id : AssetId{};
   }

   AssetStatus GetStatus() const {
      return m_Slot->status.load(std::memory_order_acquire);
   }

   bool IsReady() const {
      return m_Slot && GetStatus() == AssetStatus::Loaded;
   }

   bool IsFailed() const {
      return m_Slot && GetStatus() == AssetStatus::Failed;
   }

   // The asset, or null if it has not finished loading or failed to load.
   const T* Get() const {
      return IsReady() ? m_Slot->asset.get() : nullptr;
   }

   // Why the load failed. Only meaningful when IsFailed().
   const std::string& GetError() const {
      return m_Slot->error;
   }

   // Blocks until the asset has loaded, and returns it. Throws std::runtime_error if it
   // failed to load. For assets needed right away, such as a model being placed in a scene
   // (small: a node hierarchy with references to its meshes).
   //
   // The asset lives only while a handle to it does (the manager's cache does not keep it
   // alive), so Wait is not offered on a temporary handle: the reference it returned would
   // dangle as soon as the handle was destroyed. Keep the handle while the asset is used.
   const T& Wait() const& {
      m_Slot->status.wait(AssetStatus::Loading, std::memory_order_acquire);
      if (GetStatus() == AssetStatus::Failed) {
         throw std::runtime_error(m_Slot->error);
      }
      return *m_Slot->asset;
   }
   const T& Wait() const&& = delete;

private:
   friend class AssetManager;

   explicit AssetHandle(std::shared_ptr<AssetDetail::Slot<T>> slot)
   : m_Slot(std::move(slot)) {}

   std::shared_ptr<AssetDetail::Slot<T>> m_Slot;
};


struct AssetManagerSettings {
   // Where compiled asset files are read from: a directory of them, as in a project's
   // Library/Assets, or a pack of them (see Core/PackFile.h), as in a packaged game. At most
   // one of the two. Both empty for a manager that only holds assets given to it with Add (as
   // tests and ModelViewer do).
   std::filesystem::path directory;
   std::filesystem::path pack;
};


class AssetManager {
public:
   // Loads run on jobs, which should be a pool for background work, as loads block on file
   // I/O. The pool must outlive the manager. A pack is opened here, and throws
   // std::runtime_error if it cannot be read, as does giving both a directory and a pack.
   AssetManager(const AssetManagerSettings& settings, JobPool& jobs);
   // Waits for any load in progress to finish; queued loads are abandoned (see "Shutdown").
   ~AssetManager();

   // Load jobs refer to the manager, so it stays where it is.
   AssetManager(const AssetManager&) = delete;
   AssetManager& operator=(const AssetManager&) = delete;
   AssetManager(AssetManager&&) = delete;
   AssetManager& operator=(AssetManager&&) = delete;

   // Starts loading asset id, unless it is already loaded or loading, and returns a handle
   // to it. A load fails if the asset's file is missing or invalid, or holds a different
   // type of asset; the handle then reports the error.
   template<typename T>
   AssetHandle<T> Load(AssetId id);

   // Gives the manager an asset that is already in memory, such as one imported directly
   // from a source file. Later Loads of id return it rather than reading a file. The
   // manager keeps it for as long as the manager exists. Handles to an earlier version of
   // id keep that version.
   template<typename T>
   void Add(AssetId id, T asset);

   // Makes the next Load of id read it from its file again, for when the file has been
   // rebuilt. Handles to the version already loaded keep it. Also forgets an asset given
   // with Add.
   void Invalidate(AssetId id);

private:
   // Returns the cached slot for id if it is still alive, or null.
   std::shared_ptr<AssetDetail::SlotBase> FindSlot(AssetId id);
   // Starts a job that loads slot, or loads it now if the pool has no workers.
   void StartLoad(const std::shared_ptr<AssetDetail::SlotBase>& slot);

   const std::filesystem::path m_Directory;
   // Null without a pack. Loads read from it on any thread, which a pack allows (it never
   // changes once opened), and it outlives them, as m_Loads is destroyed first.
   std::unique_ptr<const PackFile> m_Pack;
   JobPool& m_Jobs;

   std::mutex m_CacheMutex;
   std::unordered_map<AssetId, std::weak_ptr<AssetDetail::SlotBase>> m_Cache;
   // Assets given with Add, kept alive by the manager.
   std::unordered_map<AssetId, std::shared_ptr<AssetDetail::SlotBase>> m_AddedAssets;

   // Loads started and not yet begun, for the profiler's "Assets queued" plot. Counted only
   // in profiling builds, as the counting is inside PKZL_PROFILE_PLOT.
   std::atomic<int64_t> m_QueuedCount = 0;

   // Requested by the destructor, to make queued loads give up (see "Shutdown").
   std::stop_source m_StopSource;
   // Last, so that it is destroyed first: its destructor waits for the loads, which use the
   // members above.
   JobGroup m_Loads;
};


template<typename T>
AssetHandle<T>
AssetManager::Load(const AssetId id) {
   if (const std::shared_ptr<AssetDetail::SlotBase> existing = FindSlot(id)) {
      if (existing->type == AssetTraits<T>::Type) {
         return AssetHandle<T>(std::static_pointer_cast<AssetDetail::Slot<T>>(existing));
      }
      // Asked for as the wrong type: fail this request without disturbing the cached asset.
      auto failed = std::make_shared<AssetDetail::Slot<T>>(id);
      failed->error = std::format("Asset {} is a {}, not a {}", id, GetAssetTypeName(existing->type), GetAssetTypeName(AssetTraits<T>::Type));
      failed->Finish(AssetStatus::Failed);
      return AssetHandle<T>(std::move(failed));
   }

   auto slot = std::make_shared<AssetDetail::Slot<T>>(id);
   {
      // Another thread may have started the same load since FindSlot; if so, share it.
      const std::scoped_lock lock(m_CacheMutex);
      if (const std::shared_ptr<AssetDetail::SlotBase> raced = m_Cache[id].lock(); raced && raced->type == AssetTraits<T>::Type) {
         return AssetHandle<T>(std::static_pointer_cast<AssetDetail::Slot<T>>(raced));
      }
      m_Cache[id] = slot;
   }
   StartLoad(slot);
   return AssetHandle<T>(std::move(slot));
}


template<typename T>
void
AssetManager::Add(const AssetId id, T asset) {
   auto slot = std::make_shared<AssetDetail::Slot<T>>(id);
   slot->asset = std::make_unique<const T>(std::move(asset));
   slot->Finish(AssetStatus::Loaded);

   const std::scoped_lock lock(m_CacheMutex);
   m_Cache[id] = slot;
   m_AddedAssets[id] = std::move(slot);
}

}
