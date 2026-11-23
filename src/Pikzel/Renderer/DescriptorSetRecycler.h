#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace nri {
struct DescriptorSet;
}

namespace Pikzel {

// Keeps the descriptor sets of destroyed DescriptorSet objects so that new ones can reuse them.
//
// Why
// ---
// NRI cannot return a single descriptor set to its pool: a pool is only ever reset as a
// whole, which would wipe out every set the renderer is still using. Without reuse, every
// DescriptorSet ever made from the device's pool would hold on to its slots for good, and the
// editor, which loads and releases materials again and again as assets are clicked through
// and recompiled, would eventually run the pool out. So when a DescriptorSet is destroyed its
// set comes here instead, and the next DescriptorSet made for the same layout takes it back.
// NRI's own documentation recommends this: a set is a tiny struct that is meant to be reused.
//
// The key
// -------
// A set can only be reused for the layout it was allocated with. Sets are keyed by the
// pipeline layout they came from (an id the Pipeline registers here, see AddLayout) and the
// set's index within it, rather than by comparing layouts, because NRI's Vulkan backend keeps
// a pointer into the pipeline layout inside the set, which it reads whenever the set is
// written. A set must therefore never be handed to a different pipeline than the one whose
// layout it came from, even one with an identical layout, since that one may outlive it.
//
// When a pipeline is destroyed its free sets are dropped (RemoveLayout), and any of its sets
// destroyed later are not kept. Those stay allocated in the pool, unused, which is no worse
// than not recycling at all, and pipelines are made once and kept, so it rarely happens.
//
// Keys are ids rather than the pipeline layout's address, as a new layout may be given the
// address of one destroyed earlier, which would let it pick up sets meant for another layout.
//
// When it is safe
// ---------------
// A set handed back may be rewritten by its next owner at once, so it must not still be in use
// by the GPU. That is the same rule that already governs the buffers and textures a set points
// to: whoever destroys a DescriptorSet must know that no frame in flight still uses it (after
// GraphicsDevice::WaitIdle, say, or once every frame in flight has finished since it was last
// bound). The recycler does not check this.
//
// It is safe to call from several threads.
class DescriptorSetRecycler {
public:
   // Registers a pipeline layout and returns its id, never 0.
   uint64_t AddLayout();

   // Forgets a pipeline layout and the sets kept for it, which stay allocated in their pool.
   void RemoveLayout(uint64_t layoutId);

   // A kept set for set setIndex of the given layout, or nullptr if there is none. The set still
   // holds its previous owner's descriptors, which the caller must overwrite before binding it.
   nri::DescriptorSet* Take(uint64_t layoutId, uint32_t setIndex);

   // Keeps set for reuse. Ignored if the layout has been removed.
   void Give(uint64_t layoutId, uint32_t setIndex, nri::DescriptorSet& set);

   // The number of sets kept, for all layouts. For tests and debugging.
   std::size_t GetFreeSetCount() const;

private:
   struct FreeSet {
      uint32_t setIndex = 0;
      nri::DescriptorSet* set = nullptr;
   };

   mutable std::mutex m_Mutex;
   uint64_t m_NextLayoutId = 1;

   // The free sets of each registered layout. A layout has few sets (one per register space),
   // so a list searched for the set index is enough.
   std::unordered_map<uint64_t, std::vector<FreeSet>> m_FreeSets;
};

}
