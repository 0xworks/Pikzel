#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Scene/Components/Socket.h"

#include <rtm/matrix3x4f.h>
#include <rtm/vqvf.h>

#include <utility>
#include <vector>

namespace Pikzel {

Scene::Scene()
: m_IdGenerator((static_cast<uint64_t>(std::random_device{}()) << 32) | std::random_device{}()) {}


Scene::Scene(const uint64_t idSeed)
: m_IdGenerator(idSeed) {}


Entity
Scene::CreateEntity(const Entity parent) {
   return CreateEntityInternal(GenerateId(), parent);
}


Entity
Scene::CreateEntity(std::string name, const Entity parent) {
   const Entity entity = CreateEntityInternal(GenerateId(), parent);
   m_Registry.emplace<Name>(ToEntt(entity), std::move(name));
   return entity;
}


Entity
Scene::CreateEntityWithId(const Id id, const Entity parent) {
   PKZL_CORE_ASSERT(id.Value != 0, "Zero is not a valid Id");
   PKZL_CORE_ASSERT(!m_EntitiesById.contains(id), "Another entity in the scene already has this Id");
   return CreateEntityInternal(id, parent);
}


Entity
Scene::CreateEntityInternal(const Id id, const Entity parent) {
   PKZL_CORE_ASSERT(parent.IsNull() || IsValid(parent), "Creating an entity needs a valid parent, or none");

   const entt::entity entity = m_Registry.create();
   m_Registry.emplace<Id>(entity, id);
   m_Registry.emplace<Transform>(entity);
   m_Registry.emplace<WorldTransform>(entity);
   m_Registry.emplace<Hierarchy>(entity);

   const Entity handle = FromEntt(entity);
   m_EntitiesById.emplace(id, handle);
   Link(handle, parent, GetLastChild(parent));
   return handle;
}


Id
Scene::GenerateId() {
   // Retrying on zero or on a collision is all but free: with 64 random bits, the loop
   // body runs a second time with negligible probability.
   while (true) {
      const Id id = {m_IdGenerator()};
      if (id.Value != 0 && !m_EntitiesById.contains(id)) {
         return id;
      }
   }
}


void
Scene::DestroyEntity(const Entity entity) {
   PKZL_CORE_ASSERT(IsValid(entity), "DestroyEntity() needs a valid entity");

   // Detach the subtree from the rest of the hierarchy first. Inside the subtree the links
   // need no repair, because every entity in it is about to be destroyed.
   Unlink(entity);

   // Collect the whole subtree before destroying any of it, since following the links needs
   // the entities to still exist. An explicit stack rather than recursion means a deep
   // hierarchy cannot overflow the call stack.
   std::vector<Entity> subtree;
   std::vector<Entity> stack = {entity};
   while (!stack.empty()) {
      const Entity current = stack.back();
      stack.pop_back();
      subtree.push_back(current);
      ForEachChild(current, [&stack](const Entity child) {
         stack.push_back(child);
      });
   }

   for (const Entity doomed : subtree) {
      m_EntitiesById.erase(m_Registry.get<const Id>(ToEntt(doomed)));
      m_Registry.destroy(ToEntt(doomed));
   }
}


bool
Scene::IsValid(const Entity entity) const {
   return m_Registry.valid(ToEntt(entity));
}


Entity
Scene::FindEntity(const Id id) const {
   const auto found = m_EntitiesById.find(id);
   return found != m_EntitiesById.end() ? found->second : Entity{};
}


Entity
Scene::FindEntityByHandle(const uint32_t handle) const {
   const Entity entity{handle};
   return IsValid(entity) ? entity : Entity{};
}


std::size_t
Scene::GetEntityCount() const {
   return m_EntitiesById.size();
}


void
Scene::SetParent(const Entity child, const Entity parent) {
   PKZL_CORE_ASSERT(IsValid(child), "SetParent() needs a valid child");
   PKZL_CORE_ASSERT(parent.IsNull() || IsValid(parent), "SetParent() needs a valid parent, or none");
   if (GetParent(child) != parent) {
      PlaceChild(child, parent, GetLastChild(parent));
   }
}


void
Scene::PlaceChild(const Entity child, const Entity parent, const Entity previousSibling) {
   PKZL_CORE_ASSERT(IsValid(child), "PlaceChild() needs a valid child");
   PKZL_CORE_ASSERT(parent.IsNull() || IsValid(parent), "PlaceChild() needs a valid parent, or none");
   PKZL_CORE_ASSERT(child != parent, "An entity cannot be its own parent");
   PKZL_CORE_ASSERT(parent.IsNull() || !IsAncestorOf(child, parent), "An entity cannot be moved into its own subtree");
   PKZL_CORE_ASSERT(previousSibling != child, "An entity cannot be placed after itself");
   PKZL_CORE_ASSERT(previousSibling.IsNull() || (IsValid(previousSibling) && GetParent(previousSibling) == parent), "PlaceChild() needs a previous sibling with the same parent, or none");

   Unlink(child);
   Link(child, parent, previousSibling);
}


Entity
Scene::GetParent(const Entity entity) const {
   return Get<Hierarchy>(entity).Parent;
}


bool
Scene::IsAncestorOf(const Entity ancestor, const Entity entity) const {
   PKZL_CORE_ASSERT(IsValid(ancestor) && IsValid(entity), "IsAncestorOf() needs valid entities");
   for (Entity current = GetParent(entity); !current.IsNull(); current = GetParent(current)) {
      if (current == ancestor) {
         return true;
      }
   }
   return false;
}


void
Scene::UpdateWorldTransforms() {
   PKZL_PROFILE_FUNCTION();
   // Depth-first from each root, so that an entity is always visited after its parent and
   // its parent's world transform is ready. Each stack entry carries the parent's world
   // transform with it, so nothing needs to be looked up twice. The world transform is
   // carried as a Transform, combined part by part (see CombineTransforms), and turned into
   // a matrix only to be stored.
   //
   // Every root's subtree is independent of every other's, which is what a job system will
   // be able to use: one task per subtree, or per group of small subtrees.
   //
   // A child attached to a joint (see Socket) has the joint's transform between it and its
   // parent. The joint is in the parent's space, so it slots in like one more level of the
   // hierarchy, and the parent's world transform is ready before it is needed, as for any
   // child.
   std::vector<std::pair<Entity, Transform>> stack;
   ForEachRoot([this, &stack](const Entity root) {
      stack.emplace_back(root, m_Registry.get<const Transform>(ToEntt(root)));
   });

   while (!stack.empty()) {
      const auto [entity, world] = stack.back();
      stack.pop_back();
      m_Registry.get<WorldTransform>(ToEntt(entity)).Matrix = MatrixFromTransform(world);

      ForEachChild(entity, [this, &stack, &world](const Entity child) {
         stack.emplace_back(child, CombineTransforms(m_Registry.get<const Transform>(ToEntt(child)), ToChildSpace(child, world)));
      });
   }
}


Transform
Scene::ComputeWorldTransform(const Entity entity) const {
   // Combining part by part is not associative when scales are non-uniform: each step applies
   // the parent's world scale to the child's own axes. To agree with UpdateWorldTransforms, the
   // world transform is built the same way, from the root down, so the chain of ancestors is
   // gathered first.
   std::vector<Entity> chain;
   for (Entity current = entity; !current.IsNull(); current = GetParent(current)) {
      chain.push_back(current);
   }
   Transform world = Get<Transform>(chain.back());
   for (auto it = chain.rbegin() + 1; it != chain.rend(); ++it) {
      world = CombineTransforms(Get<Transform>(*it), ToChildSpace(*it, world));
   }
   return world;
}


Transform
Scene::ComputeParentWorldTransform(const Entity entity) const {
   const Entity parent = GetParent(entity);
   return parent.IsNull() ? Transform{} : ToChildSpace(entity, ComputeWorldTransform(parent));
}


Transform
Scene::ToChildSpace(const Entity child, const Transform& parentWorld) const {
   const Socket* socket = m_Registry.try_get<const Socket>(ToEntt(child));
   return socket != nullptr ? CombineTransforms(socket->JointTransform, parentWorld) : parentWorld;
}


rtm::matrix3x4f
Scene::ComputeWorldMatrix(const Entity entity) const {
   return MatrixFromTransform(ComputeWorldTransform(entity));
}


// Finding a parent's last child walks the list, which is cheap for the handful of children most
// entities have. A LastChild link would make it constant time, at the cost of one more link to keep
// consistent, and a larger Hierarchy for every entity.
Entity
Scene::GetLastChild(const Entity parent) const {
   if (parent.IsNull()) {
      return m_LastRoot;
   }
   Entity last;
   ForEachChild(parent, [&last](const Entity child) {
      last = child;
   });
   return last;
}


void
Scene::Link(const Entity child, const Entity parent, const Entity previousSibling) {
   Hierarchy& childHierarchy = GetHierarchy(child);
   PKZL_CORE_ASSERT(childHierarchy.Parent.IsNull() && childHierarchy.PrevSibling.IsNull() && childHierarchy.NextSibling.IsNull(), "Link() needs an unlinked entity");

   // The link that is to lead to child: its previous sibling's, or the start of the list it is in.
   Entity& first = parent.IsNull() ? m_FirstRoot : GetHierarchy(parent).FirstChild;
   Entity& link = previousSibling.IsNull() ? first : GetHierarchy(previousSibling).NextSibling;
   childHierarchy.Parent = parent;
   childHierarchy.PrevSibling = previousSibling;
   childHierarchy.NextSibling = std::exchange(link, child);
   if (!childHierarchy.NextSibling.IsNull()) {
      GetHierarchy(childHierarchy.NextSibling).PrevSibling = child;
   } else if (parent.IsNull()) {
      m_LastRoot = child;
   }
}


void
Scene::Unlink(const Entity child) {
   Hierarchy& childHierarchy = GetHierarchy(child);
   const bool isRoot = childHierarchy.Parent.IsNull();
   Entity& first = isRoot ? m_FirstRoot : GetHierarchy(childHierarchy.Parent).FirstChild;
   Entity& link = childHierarchy.PrevSibling.IsNull() ? first : GetHierarchy(childHierarchy.PrevSibling).NextSibling;
   link = childHierarchy.NextSibling;
   if (!childHierarchy.NextSibling.IsNull()) {
      GetHierarchy(childHierarchy.NextSibling).PrevSibling = childHierarchy.PrevSibling;
   } else if (isRoot) {
      m_LastRoot = childHierarchy.PrevSibling;
   }

   childHierarchy.Parent = {};
   childHierarchy.PrevSibling = {};
   childHierarchy.NextSibling = {};
}


Hierarchy&
Scene::GetHierarchy(const Entity entity) {
   return m_Registry.get<Hierarchy>(ToEntt(entity));
}

}
