#include "Pikzel/Scene/EntityReferences.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Scene/Scene.h"

#include <map>
#include <span>
#include <string>

namespace Pikzel {

namespace {

// Walks the fields of one object (a component, or an element of a List), recursing into the
// elements of List fields, whose own fields may hold references too.
void
VisitFields(const std::span<const FieldDescription> fields, void* object, const EntityReferenceVisitor& visit) {
   for (const FieldDescription& field : fields) {
      if (field.type == FieldType::Id && field.settings.hint == FieldHint::Entity) {
         Id& id = field.Get<Id>(object);
         if (id.Value != 0) {
            visit(id);
         }
      } else if (field.type == FieldType::IdMap && field.settings.hint == FieldHint::Entity) {
         for (auto& [name, id] : field.Get<std::map<std::string, Id>>(object)) {
            if (id.Value != 0) {
               visit(id);
            }
         }
      } else if (field.type == FieldType::List) {
         const std::size_t size = field.GetListSize(object);
         for (std::size_t i = 0; i < size; ++i) {
            VisitFields(field.elementFields, field.GetListElement(object, i), visit);
         }
      }
   }
}

}


void
ForEachEntityReference(const ComponentDescription& description, void* component, const EntityReferenceVisitor& visit) {
   VisitFields(description.fields, component, visit);
   if (description.visitEntityReferences != nullptr) {
      description.visitEntityReferences(component, visit);
   }
}


std::vector<UnresolvedEntityReference>
FindUnresolvedEntityReferences(const Scene& scene, const ComponentRegistry& registry) {
   std::vector<UnresolvedEntityReference> unresolved;
   scene.Each<const Id>([&](const Entity entity, const Id&) {
      for (const ComponentDescription& description : registry.GetComponents()) {
         const void* component = description.tryGetConst(scene, entity);
         if (component == nullptr) {
            continue;
         }
         // The visitor only reads, so the component is not changed. Visiting is written once,
         // for changing references, rather than again for reading them.
         ForEachEntityReference(description, const_cast<void*>(component), [&](Id& target) {
            if (scene.FindEntity(target).IsNull()) {
               unresolved.push_back({.entity = entity, .component = description.name, .target = target});
            }
         });
      }
   });
   return unresolved;
}


void
RemapEntityReferences(Scene& scene, const ComponentRegistry& registry, const Entity entity, const std::unordered_map<Id, Id>& newIds) {
   for (const ComponentDescription& description : registry.GetComponents()) {
      void* component = description.tryGet(scene, entity);
      if (component == nullptr) {
         continue;
      }
      ForEachEntityReference(description, component, [&newIds](Id& target) {
         if (const auto found = newIds.find(target); found != newIds.end()) {
            target = found->second;
         }
      });
   }
}

}
