#include "Pikzel/Renderer/DescriptorSetRecycler.h"

#include <algorithm>

namespace Pikzel {

uint64_t
DescriptorSetRecycler::AddLayout() {
   const std::scoped_lock lock(m_Mutex);
   const uint64_t layoutId = m_NextLayoutId++;
   m_FreeSets.emplace(layoutId, std::vector<FreeSet>{});
   return layoutId;
}


void
DescriptorSetRecycler::RemoveLayout(const uint64_t layoutId) {
   const std::scoped_lock lock(m_Mutex);
   m_FreeSets.erase(layoutId);
}


nri::DescriptorSet*
DescriptorSetRecycler::Take(const uint64_t layoutId, const uint32_t setIndex) {
   const std::scoped_lock lock(m_Mutex);
   const auto layout = m_FreeSets.find(layoutId);
   if (layout == m_FreeSets.end()) {
      return nullptr;
   }
   std::vector<FreeSet>& freeSets = layout->second;
   const auto freeSet = std::ranges::find(freeSets, setIndex, &FreeSet::setIndex);
   if (freeSet == freeSets.end()) {
      return nullptr;
   }
   nri::DescriptorSet* const set = freeSet->set;
   // Order does not matter, so the last element fills the gap.
   *freeSet = freeSets.back();
   freeSets.pop_back();
   return set;
}


void
DescriptorSetRecycler::Give(const uint64_t layoutId, const uint32_t setIndex, nri::DescriptorSet& set) {
   const std::scoped_lock lock(m_Mutex);
   if (const auto layout = m_FreeSets.find(layoutId); layout != m_FreeSets.end()) {
      layout->second.push_back({.setIndex = setIndex, .set = &set});
   }
}


std::size_t
DescriptorSetRecycler::GetFreeSetCount() const {
   const std::scoped_lock lock(m_Mutex);
   std::size_t count = 0;
   for (const auto& [layoutId, freeSets] : m_FreeSets) {
      count += freeSets.size();
   }
   return count;
}

}
