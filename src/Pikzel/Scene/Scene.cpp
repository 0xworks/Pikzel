#include "Pikzel/Scene/Scene.h"

#include <rtm/matrix3x4f.h>
#include <rtm/vqvf.h>

#include <vector>

namespace Pikzel {

Scene::Scene()
: m_IdGenerator((static_cast<uint64_t>(std::random_device{}()) << 32) | std::random_device{}()) {}


Scene::Scene(const uint64_t idSeed)
: m_IdGenerator(idSeed) {}


Entity Scene::CreateEntity(const Entity parent) {
   return CreateEntityInternal(GenerateId(), parent);
}


Entity Scene::CreateEntity(std::string name, const Entity parent) {
   const Entity entity = CreateEntityInternal(GenerateId(), parent);
   m_Registry.emplace<Name>(ToEntt(entity), std::move(name));
   return entity;
}


Entity Scene::CreateEntityWithId(const Id id, const Entity parent) {
   assert(id.Value != 0 && "Zero is not a valid Id");
   assert(!m_EntitiesById.contains(id) && "Another entity in the scene already has this Id");
   return CreateEntityInternal(id, parent);
}


Entity Scene::CreateEntityInternal(const Id id, const Entity parent) {
   assert((parent.IsNull() || IsValid(parent)) && "Creating an entity needs a valid parent, or none");

   const entt::entity entity = m_Registry.create();
   m_Registry.emplace<Id>(entity, id);
   m_Registry.emplace<Transform>(entity);
   m_Registry.emplace<WorldTransform>(entity);
   m_Registry.emplace<Hierarchy>(entity);

   const Entity handle = FromEntt(entity);
   m_EntitiesById.emplace(id, handle);
   Link(handle, parent);
   return handle;
}


Id Scene::GenerateId() {
   // Retrying on zero or on a collision is all but free: with 64 random bits, the loop
   // body runs a second time with negligible probability.
   while (true) {
      const Id id = {m_IdGenerator()};
      if (id.Value != 0 && !m_EntitiesById.contains(id)) {
         return id;
      }
   }
}


void Scene::DestroyEntity(const Entity entity) {
   assert(IsValid(entity) && "DestroyEntity() needs a valid entity");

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


bool Scene::IsValid(const Entity entity) const {
   return m_Registry.valid(ToEntt(entity));
}


Entity Scene::FindEntity(const Id id) const {
   const auto found = m_EntitiesById.find(id);
   return found != m_EntitiesById.end() ? found->second : Entity{};
}


Entity Scene::FindEntityByHandle(const uint32_t handle) const {
   const Entity entity{handle};
   return IsValid(entity) ? entity : Entity{};
}


std::size_t Scene::GetEntityCount() const {
   return m_EntitiesById.size();
}


void Scene::SetParent(const Entity child, const Entity parent) {
   assert(IsValid(child) && "SetParent() needs a valid child");
   assert((parent.IsNull() || IsValid(parent)) && "SetParent() needs a valid parent, or none");
   assert(child != parent && "An entity cannot be its own parent");
   assert((parent.IsNull() || !IsAncestorOf(child, parent)) && "An entity cannot be moved into its own subtree");

   if (GetParent(child) == parent) {
      return;
   }
   Unlink(child);
   Link(child, parent);
}


Entity Scene::GetParent(const Entity entity) const {
   return Get<Hierarchy>(entity).Parent;
}


bool Scene::IsAncestorOf(const Entity ancestor, const Entity entity) const {
   assert(IsValid(ancestor) && IsValid(entity) && "IsAncestorOf() needs valid entities");
   for (Entity current = GetParent(entity); !current.IsNull(); current = GetParent(current)) {
      if (current == ancestor) {
         return true;
      }
   }
   return false;
}


void Scene::UpdateWorldTransforms() {
   // Depth-first from each root, so that an entity is always visited after its parent and
   // its parent's world transform is ready. Each stack entry carries the parent's world
   // transform with it, so nothing needs to be looked up twice.
   //
   // Every root's subtree is independent of every other's, which is what a job system will
   // be able to use: one task per subtree, or per group of small subtrees.
   std::vector<std::pair<Entity, rtm::matrix3x4f>> stack;
   for (const auto [entity, hierarchy] : m_Registry.view<const Hierarchy>().each()) {
      if (hierarchy.Parent.IsNull()) {
         stack.emplace_back(FromEntt(entity), rtm::matrix_identity());
      }
   }

   while (!stack.empty()) {
      const auto [entity, parentWorld] = stack.back();
      stack.pop_back();

      // Row vectors: the local transform applies first, then the parent's (see
      // Renderer/ShaderTypes.h).
      const Transform& transform = m_Registry.get<const Transform>(ToEntt(entity));
      const rtm::vqvf local = {transform.Rotation, transform.Translation, transform.Scale};
      const rtm::matrix3x4f world = rtm::matrix_mul(rtm::matrix_from_vqv(local), parentWorld);
      m_Registry.get<WorldTransform>(ToEntt(entity)).Matrix = world;

      ForEachChild(entity, [&stack, &world](const Entity child) {
         stack.emplace_back(child, world);
      });
   }
}


rtm::matrix3x4f Scene::ComputeWorldMatrix(const Entity entity) const {
   // Row vectors: each ancestor's transform is applied after its child's, so walking up the
   // hierarchy multiplies on the right.
   rtm::matrix3x4f world = rtm::matrix_identity();
   for (Entity current = entity; !current.IsNull(); current = GetParent(current)) {
      const Transform& transform = Get<Transform>(current);
      world = rtm::matrix_mul(world, rtm::matrix_from_vqv(transform.Rotation, transform.Translation, transform.Scale));
   }
   return world;
}


void Scene::Link(const Entity child, const Entity parent) {
   Hierarchy& childHierarchy = GetHierarchy(child);
   assert(childHierarchy.Parent.IsNull() && childHierarchy.PrevSibling.IsNull() && childHierarchy.NextSibling.IsNull() && "Link() needs an unlinked entity");
   if (parent.IsNull()) {
      return;
   }
   childHierarchy.Parent = parent;

   // Append after the last child, so that children keep the order they were added in. That
   // order is meaningful: the editor shows it, and it follows the order in source files.
   // Finding the last child walks the list, which is cheap for the handful of children
   // most entities have. A LastChild link would make it constant time, at the cost of one
   // more link to keep consistent.
   Hierarchy& parentHierarchy = GetHierarchy(parent);
   if (parentHierarchy.FirstChild.IsNull()) {
      parentHierarchy.FirstChild = child;
      return;
   }
   Entity last = parentHierarchy.FirstChild;
   while (!GetHierarchy(last).NextSibling.IsNull()) {
      last = GetHierarchy(last).NextSibling;
   }
   GetHierarchy(last).NextSibling = child;
   childHierarchy.PrevSibling = last;
}


void Scene::Unlink(const Entity child) {
   Hierarchy& childHierarchy = GetHierarchy(child);
   if (childHierarchy.Parent.IsNull()) {
      return;
   }

   if (childHierarchy.PrevSibling.IsNull()) {
      GetHierarchy(childHierarchy.Parent).FirstChild = childHierarchy.NextSibling;
   } else {
      GetHierarchy(childHierarchy.PrevSibling).NextSibling = childHierarchy.NextSibling;
   }
   if (!childHierarchy.NextSibling.IsNull()) {
      GetHierarchy(childHierarchy.NextSibling).PrevSibling = childHierarchy.PrevSibling;
   }

   childHierarchy.Parent = {};
   childHierarchy.PrevSibling = {};
   childHierarchy.NextSibling = {};
}


Hierarchy& Scene::GetHierarchy(const Entity entity) {
   return m_Registry.get<Hierarchy>(ToEntt(entity));
}

}
