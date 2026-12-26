#pragma once

#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Guid.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Scene/Scene.h"

#include <any>
#include <concepts>
#include <deque>
#include <functional>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeindex>
#include <vector>

// The component types that tools know about, and descriptions of their fields.
//
// Code that works with one component type uses the type directly: scene.Get<Light>(entity).
// Code that works with every component type, such as the scene serializer, or the editor's
// properties panel and its Add Component menu, cannot list the types itself: it would have to
// change every time a component type was added, and could never know about the components of
// a game built on the engine. Instead it walks a ComponentRegistry, in which each component
// type is registered once, with its name and a description of its fields.
//
// Each registered component gets a ComponentDescription: its name, its fields (see
// Core/Reflection.h) and functions that reach it in a Scene without naming its type (has,
// tryGet, add, remove, copy, assign). That is type erasure: the functions are instantiated from templates
// when the type is registered, and afterwards are plain function pointers that work on void*.
//
// The registry is an ordinary object rather than a global, so a program decides what it
// contains and passes it to whatever needs it. RegisterSceneComponents (SceneComponents.h)
// adds the engine's own components; subsystems and games add theirs the same way:
//
//    registry.Register<Light>("Light")
//       .Field<&Light::Intensity>("intensity", {.min = 0.0f})
//       .Field<&Light::Range>("range", {.unit = "m"});
//
// Registration happens once, at startup. The registry is not synchronised: after
// registration it is only read, which is safe from any number of threads.
namespace Pikzel {

// Called with each reference to another entity that a component holds, as that entity's Id (see
// EntityReferences.h). It may change the Id, to point the reference at another entity.
using EntityReferenceVisitor = std::function<void(Id& target)>;

// Called with each asset a component refers to, by its id (see AssetReferences.h).
using AssetReferenceVisitor = std::function<void(const Guid& asset)>;

struct ComponentDescription {
   // The component's name in scene files, and for looking it up. PascalCase, like the type.
   std::string_view name;
   // Names the component was saved under before it was renamed, oldest first. Find accepts
   // them too, so files written before a rename still load, and are saved under the new name
   // (see "Renaming a component" in docs/SceneSerialization.md).
   std::vector<std::string_view> formerNames;
   // The name for people: "MeshInstance" is shown as "Mesh Instance".
   std::string label;
   std::type_index type;
   // Every entity has core components (see CoreComponent in Scene.h), so they cannot be added
   // or removed, and add and remove are null.
   bool isCore = false;
   // In the order they were registered, which is the order they are saved in and shown in.
   std::vector<FieldDescription> fields;

   // Reach the component through a scene. tryGet returns null if the entity has no such
   // component; add attaches a default-constructed one and returns it.
   bool (*has)(const Scene& scene, Entity entity) = nullptr;
   void* (*tryGet)(Scene& scene, Entity entity) = nullptr;
   const void* (*tryGetConst)(const Scene& scene, Entity entity) = nullptr;
   void* (*add)(Scene& scene, Entity entity) = nullptr;
   void (*remove)(Scene& scene, Entity entity) = nullptr;

   // Copy a component's whole value out of a scene, and put one back, for tools that save and
   // restore an entity's state, such as editor undo (see EntitySnapshot.h). copy returns an
   // empty std::any if the entity has no such component. assign adds the component if the
   // entity does not have it, and replaces its value if it does; value must hold this type.
   std::any (*copy)(const Scene& scene, Entity entity) = nullptr;
   void (*assign)(Scene& scene, Entity entity, const std::any& value) = nullptr;
   // The component a value from copy holds, for reading its fields. Null if value is empty.
   const void* (*getValue)(const std::any& value) = nullptr;

   // For a component that holds references to entities where its fields cannot describe them,
   // such as a Script's field values, which are inside a JSON object: calls visit with each of
   // them. Null for most components, whose references are all fields with FieldHint::Entity,
   // which ForEachEntityReference finds by itself. Set with ComponentBuilder::EntityReferences.
   void (*visitEntityReferences)(void* component, const EntityReferenceVisitor& visit) = nullptr;

   // The same, for references to assets: a Script's Prefab fields, say. Null for most components,
   // whose references are all fields with FieldHint::Asset, which ListAssetReferences finds by
   // itself. Set with ComponentBuilder::AssetReferences.
   void (*visitAssetReferences)(const void* component, const AssetReferenceVisitor& visit) = nullptr;

   // The field with the given name, or null.
   const FieldDescription* FindField(std::string_view fieldName) const;
};

// Adds field descriptions to a component as it is registered (see ComponentRegistry). Each
// function checks, at compile time, that the member belongs to T.
template<typename T>
class ComponentBuilder {
public:
   explicit ComponentBuilder(ComponentDescription& description)
   : m_Description(description) {}

   // Records a name the component used to be registered under, so that scene files saved
   // with it still load. Like the component's name, it must outlive the registry. A former
   // name stays reserved: registering another component under it would make old files mean
   // something else, so Register refuses it.
   ComponentBuilder& FormerName(const std::string_view name) {
      PKZL_CORE_ASSERT(name != m_Description.name, "A component's former name must differ from its name");
      m_Description.formerNames.push_back(name);
      return *this;
   }

   template<auto... Members>
   ComponentBuilder& Field(const std::string_view name, const FieldSettings& settings = {}) {
      CheckOwner<Members...>();
      return Add(MakeField<Members...>(name, settings));
   }

   template<auto... Members>
   ComponentBuilder& Vector3Field(const std::string_view name, const FieldSettings& settings = {}) {
      CheckOwner<Members...>();
      return Add(MakeVector3Field<Members...>(name, settings));
   }

   template<auto... Members>
   ComponentBuilder& QuaternionField(const std::string_view name, const FieldSettings& settings = {}) {
      CheckOwner<Members...>();
      return Add(MakeQuaternionField<Members...>(name, settings));
   }

   template<auto... Members>
   ComponentBuilder& Vector3MapField(const std::string_view name, const FieldSettings& settings = {}) {
      CheckOwner<Members...>();
      return Add(MakeVector3MapField<Members...>(name, settings));
   }

   template<auto... Members>
   ComponentBuilder& QuaternionMapField(const std::string_view name, const FieldSettings& settings = {}) {
      CheckOwner<Members...>();
      return Add(MakeQuaternionMapField<Members...>(name, settings));
   }

   template<auto... Members>
   ComponentBuilder& ListField(const std::string_view name, std::vector<FieldDescription> elementFields, const FieldSettings& settings = {}) {
      CheckOwner<Members...>();
      return Add(MakeListField<Members...>(name, std::move(elementFields), settings));
   }

   template<auto... Members>
   ComponentBuilder& JsonObjectField(const std::string_view name, const FieldSettings& settings = {}) {
      CheckOwner<Members...>();
      return Add(MakeJsonObjectField<Members...>(name, settings));
   }

   // Names a function that visits the references to entities the component holds where its
   // fields cannot say so (see ComponentDescription::visitEntityReferences). Visit is a template
   // argument, as the members are for Field, so that it can be wrapped in a plain function
   // pointer that takes void*.
   template<auto Visit>
      requires std::invocable<decltype(Visit), T&, const EntityReferenceVisitor&>
   ComponentBuilder& EntityReferences() {
      m_Description.visitEntityReferences = [](void* component, const EntityReferenceVisitor& visit) {
         Visit(*static_cast<T*>(component), visit);
      };
      return *this;
   }

   // As EntityReferences, for the assets the component refers to where its fields cannot say so
   // (see ComponentDescription::visitAssetReferences).
   template<auto Visit>
      requires std::invocable<decltype(Visit), const T&, const AssetReferenceVisitor&>
   ComponentBuilder& AssetReferences() {
      m_Description.visitAssetReferences = [](const void* component, const AssetReferenceVisitor& visit) {
         Visit(*static_cast<const T*>(component), visit);
      };
      return *this;
   }

private:
   template<auto... Members>
   static constexpr void CheckOwner() {
      static_assert(std::same_as<Detail::OwnerOf<Members...>, T>, "The field must be a member of the component being registered");
   }

   ComponentBuilder& Add(FieldDescription field) {
      PKZL_CORE_ASSERT(m_Description.FindField(field.name) == nullptr, "Two fields of a component have the same name");
      m_Description.fields.push_back(std::move(field));
      return *this;
   }

private:
   ComponentDescription& m_Description;
};

class ComponentRegistry {
public:
   // Registers component type T under name, and returns a builder for describing its fields.
   // Each type, and each name, can be registered once. The registry keeps a view of name, so
   // it must outlive the registry: normally it is a string literal.
   //
   // Id, Hierarchy and WorldTransform are not registered: Scene manages the first two, and
   // the last is derived. Tag components (with no data members) are not supported yet.
   template<typename T>
   ComponentBuilder<T> Register(const std::string_view name) {
      static_assert(!SceneManagedComponent<T> && !std::same_as<T, WorldTransform>, "Id, Hierarchy and WorldTransform are managed by Scene");
      static_assert(!std::is_empty_v<T>, "Tag components are not supported yet");
      static_assert(std::default_initializable<T>, "Registered components must be default-constructible, so that tools can add them");
      static_assert(std::copy_constructible<T> && std::is_copy_assignable_v<T>, "Registered components must be copyable, so that tools can save and restore them");
      PKZL_CORE_ASSERT(Find(name) == nullptr, "A component with this name is already registered");
      PKZL_CORE_ASSERT(Find<T>() == nullptr, "This component type is already registered");

      ComponentDescription& description = m_Components.emplace_back(ComponentDescription{.name = name, .label = MakeDisplayLabel(name), .type = typeid(T)});
      description.isCore = CoreComponent<T>;
      description.has = [](const Scene& scene, const Entity entity) {
         return scene.Has<T>(entity);
      };
      description.tryGet = [](Scene& scene, const Entity entity) -> void* {
         return scene.TryGet<T>(entity);
      };
      description.tryGetConst = [](const Scene& scene, const Entity entity) -> const void* {
         return scene.TryGet<T>(entity);
      };
      if constexpr (!CoreComponent<T>) {
         description.add = [](Scene& scene, const Entity entity) -> void* {
            return &scene.Add<T>(entity);
         };
         description.remove = [](Scene& scene, const Entity entity) {
            scene.Remove<T>(entity);
         };
      }
      description.copy = [](const Scene& scene, const Entity entity) -> std::any {
         if (const T* component = scene.TryGet<T>(entity)) {
            return *component;
         }
         return {};
      };
      description.assign = [](Scene& scene, const Entity entity, const std::any& value) {
         const T& component = std::any_cast<const T&>(value);
         if (T* existing = scene.TryGet<T>(entity)) {
            *existing = component;
         } else if constexpr (!CoreComponent<T>) {
            scene.Add<T>(entity, component);
         }
      };
      description.getValue = [](const std::any& value) -> const void* {
         return std::any_cast<T>(&value);
      };
      return ComponentBuilder<T>(description);
   }

   // The component registered under name, or under a former name (see
   // ComponentBuilder::FormerName), or null. Everything that looks a component up by a name
   // read from outside the program (scene files, a script assembly's component table) goes
   // through here, so all of it follows a rename.
   const ComponentDescription* Find(std::string_view name) const;

   // The description of component type T, or null if it is not registered.
   template<typename T>
   const ComponentDescription* Find() const {
      return Find(std::type_index(typeid(T)));
   }

   const ComponentDescription* Find(std::type_index type) const;

   // Every registered component, in the order registered. A deque, so that registering more
   // components does not move the descriptions that pointers from Find refer to.
   const std::deque<ComponentDescription>& GetComponents() const {
      return m_Components;
   }

private:
   // Searched linearly: there are tens of component types, not thousands, and lookups happen
   // when loading and in tools, not every frame.
   std::deque<ComponentDescription> m_Components;
};

}
