#pragma once

#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>

namespace Pikzel {

class Scene;

// A handle to an entity in a Scene.
//
// An entity has no data of its own: it is an identifier that components are attached to.
// Entity is a small value type, cheap to copy and safe to store anywhere, including inside
// other components (see Hierarchy) and, later, on the managed side of scripting. It does not
// know which Scene it belongs to and does not keep anything alive. All operations on it go
// through the Scene: scene.Get<Transform>(entity).
//
// The identifier packs two numbers (this is EnTT's scheme, which Scene uses underneath):
//  - an index, the entity's slot in the scene's storage, which is reused once the entity
//    is destroyed;
//  - a version, which the scene increments each time the slot is reused.
// A handle to a destroyed entity therefore keeps its old version, and Scene::IsValid can
// tell that it no longer refers to a live entity, even if the slot now holds a new one.
// The version has a limited range (12 bits), so after thousands of reuses of the same slot
// an old handle could match again. Code should not rely on stale-handle detection for
// correctness over long periods, only use it to catch mistakes.
//
// This header deliberately does not include EnTT. The identifier is held as a plain integer
// and only Scene converts it to and from EnTT's type, so code that uses components and
// handles does not depend on the ECS library.
class Entity {
public:
   // A default-constructed handle is null: it refers to no entity, and is never valid.
   constexpr Entity() = default;

   constexpr bool IsNull() const {
      return m_Handle == s_NullHandle;
   }

   // The raw handle value: index and version together. Useful for hashing, debugging output
   // and passing a handle across a language boundary. Not meaningful outside its scene.
   constexpr uint32_t GetHandle() const {
      return m_Handle;
   }

   // The entity's slot in its scene. Not meaningful for a null handle.
   uint32_t GetIndex() const;

   // How many times the slot has been reused before this entity. Not meaningful for a
   // null handle.
   uint32_t GetVersion() const;

   constexpr bool operator==(const Entity&) const = default;

private:
   // Only Scene creates handles to real entities.
   friend class Scene;

   constexpr explicit Entity(const uint32_t handle)
   : m_Handle(handle) {}

   // EnTT's null entity: every bit of index and version set (checked in Scene.h).
   static constexpr uint32_t s_NullHandle = 0xFFFF'FFFF;

   uint32_t m_Handle = s_NullHandle;
};

}


template<>
struct std::hash<Pikzel::Entity> {
   std::size_t operator()(const Pikzel::Entity entity) const noexcept {
      return std::hash<uint32_t>{}(entity.GetHandle());
   }
};


// Formats as "Entity(index v version)" without the spaces, for example "Entity(12v3)",
// or "Entity(null)".
template<>
struct std::formatter<Pikzel::Entity> {
   constexpr auto parse(std::format_parse_context& context) {
      return context.begin();
   }

   auto format(const Pikzel::Entity entity, std::format_context& context) const {
      if (entity.IsNull()) {
         return std::format_to(context.out(), "Entity(null)");
      }
      return std::format_to(context.out(), "Entity({}v{})", entity.GetIndex(), entity.GetVersion());
   }
};
