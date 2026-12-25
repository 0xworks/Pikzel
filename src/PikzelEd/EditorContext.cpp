#include "PikzelEd/EditorContext.h"
#include "Pikzel/Scene/Scene.h"

#include <format>

namespace Pikzel {

std::string
GetEntityLabel(const Scene& scene, const Entity entity) {
   const Name* name = scene.TryGet<Name>(entity);
   return name != nullptr && !name->Value.empty() ? name->Value : std::string(UnnamedEntityLabel);
}


std::string
GetEntitiesLabel(const Scene& scene, const std::span<const Entity> entities) {
   return entities.size() == 1 ? GetEntityLabel(scene, entities.front()) : std::format("{} Entities", entities.size());
}

}
