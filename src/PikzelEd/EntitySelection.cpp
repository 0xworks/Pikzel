#include "PikzelEd/EntitySelection.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Scene/Scene.h"

#include <algorithm>
#include <unordered_set>
#include <utility>

namespace Pikzel {

namespace {

// Walks the hierarchy from its roots, listing those of entities it meets. With isTopmostOnly, it goes
// no further down once it finds one. It visits the whole scene, but so does drawing the hierarchy
// panel, every frame. One entity, the usual selection, needs no walk.
std::vector<Entity>
FindInHierarchy(const Scene& scene, const std::span<const Entity> entities, const bool isTopmostOnly) {
   if (entities.empty()) {
      return {};
   }
   if (entities.size() == 1) {
      return scene.IsValid(entities.front()) ? std::vector{entities.front()} : std::vector<Entity>();
   }

   std::vector<Entity> roots;
   scene.Each<const Hierarchy>([&roots](const Entity entity, const Hierarchy& hierarchy) {
      if (hierarchy.Parent.IsNull()) {
         roots.push_back(entity);
      }
   });
   const std::unordered_set<Entity> wanted(entities.begin(), entities.end());
   std::vector<Entity> found;
   const auto visit = [&](this const auto& self, const Entity entity) -> void {
      if (wanted.contains(entity)) {
         found.push_back(entity);
         if (isTopmostOnly) {
            return;
         }
      }
      scene.ForEachChild(entity, self);
   };
   for (const Entity root : roots) {
      visit(root);
   }
   return found;
}

}


bool
EntitySelection::IsEmpty() const {
   return m_Entities.empty();
}


bool
EntitySelection::Contains(const Entity entity) const {
   return std::ranges::contains(m_Entities, entity);
}


Entity
EntitySelection::GetActive() const {
   return m_Entities.empty() ? Entity() : m_Entities.back();
}


std::span<const Entity>
EntitySelection::GetEntities() const {
   return m_Entities;
}


void
EntitySelection::Clear() {
   m_Entities.clear();
}


void
EntitySelection::Set(const Entity entity) {
   m_Entities.clear();
   if (!entity.IsNull()) {
      m_Entities.push_back(entity);
   }
}


void
EntitySelection::Set(std::vector<Entity> entities) {
   PKZL_ASSERT(!std::ranges::contains(entities, Entity()), "A null entity cannot be selected");
   m_Entities = std::move(entities);
}


void
EntitySelection::Add(const std::span<const Entity> entities) {
   PKZL_ASSERT(!std::ranges::contains(entities, Entity()), "A null entity cannot be selected");
   std::unordered_set<Entity> selected(m_Entities.begin(), m_Entities.end());
   for (const Entity entity : entities) {
      if (selected.insert(entity).second) {
         m_Entities.push_back(entity);
      }
   }
}


void
EntitySelection::Toggle(const Entity entity) {
   PKZL_ASSERT(!entity.IsNull(), "A null entity cannot be selected");
   if (std::erase(m_Entities, entity) == 0) {
      m_Entities.push_back(entity);
   }
}


void
EntitySelection::SetActive(const Entity entity) {
   const auto found = std::ranges::find(m_Entities, entity);
   PKZL_ASSERT(found != m_Entities.end(), "Only a selected entity can be the active one");
   std::rotate(found, found + 1, m_Entities.end());
}


void
EntitySelection::SetRange(const std::span<const Entity> rows, const Entity anchor, const Entity target) {
   auto first = std::ranges::find(rows, anchor);
   auto last = std::ranges::find(rows, target);
   if (first == rows.end() || last == rows.end()) {
      Set(target);
      return;
   }
   if (last < first) {
      std::swap(first, last);
   }
   m_Entities.assign(first, last + 1);
   SetActive(target);
}


void
EntitySelection::RemoveInvalid(const Scene& scene) {
   std::erase_if(m_Entities, [&scene](const Entity entity) {
      return !scene.IsValid(entity);
   });
}


std::vector<Entity>
GetTopmostEntities(const Scene& scene, const std::span<const Entity> entities) {
   return FindInHierarchy(scene, entities, true);
}


std::vector<Entity>
SortByHierarchy(const Scene& scene, const std::span<const Entity> entities) {
   return FindInHierarchy(scene, entities, false);
}

}
