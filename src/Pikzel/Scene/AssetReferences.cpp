#include "Pikzel/Scene/AssetReferences.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/SceneSerializer.h"

#include <algorithm>
#include <map>
#include <span>
#include <string>

namespace Pikzel {

namespace {

// Walks the fields of one object (a component, or an element of a List), recursing into the
// elements of List fields, whose own fields may hold references too, as entity references are
// found (see EntityReferences.cpp).
void
AddFieldReferences(const std::span<const FieldDescription> fields, const void* object, std::vector<AssetId>& references) {
   for (const FieldDescription& field : fields) {
      if (field.type == FieldType::Guid && field.settings.hint == FieldHint::Asset) {
         if (const Guid& id = field.Get<Guid>(object); !id.IsNull()) {
            references.push_back(id);
         }
      } else if (field.type == FieldType::GuidMap && field.settings.hint == FieldHint::Asset) {
         for (const auto& [name, id] : field.Get<std::map<std::string, Guid>>(object)) {
            if (!id.IsNull()) {
               references.push_back(id);
            }
         }
      } else if (field.type == FieldType::List) {
         const std::size_t size = field.GetListSize(object);
         for (std::size_t i = 0; i < size; ++i) {
            AddFieldReferences(field.elementFields, field.GetListElement(object, i), references);
         }
      }
   }
}

}


std::vector<AssetId>
ListAssetReferences(const Scene& scene, const ComponentRegistry& registry) {
   std::vector<AssetId> references;
   scene.Each<const Id>([&](const Entity entity, const Id&) {
      for (const ComponentDescription& description : registry.GetComponents()) {
         if (const void* component = description.tryGetConst(scene, entity)) {
            AddFieldReferences(description.fields, component, references);
            if (description.visitAssetReferences) {
               description.visitAssetReferences(component, [&](const Guid& id) {
                  if (!id.IsNull()) {
                     references.push_back(id);
                  }
               });
            }
         }
      }
   });
   std::ranges::sort(references);
   const auto [first, last] = std::ranges::unique(references);
   references.erase(first, last);
   return references;
}


SceneDependencyReader
MakeSceneDependencyReader(const ComponentRegistry& registry) {
   return [&registry](const std::string_view sceneText) {
      // A scene file's paths are relative to the file, but an asset's dependencies are ids, so
      // where the paths would resolve to does not matter here.
      return ListAssetReferences(DeserializeScene(sceneText, registry, {}), registry);
   };
}

}
